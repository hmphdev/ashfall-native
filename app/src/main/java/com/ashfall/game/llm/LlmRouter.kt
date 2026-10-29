package com.ashfall.game.llm

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.job
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedReader
import java.io.IOException
import java.io.InputStreamReader
import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URL
import kotlin.coroutines.coroutineContext

data class ChatMsg(val role: String, val text: String)  // role: "user" | "assistant"

class LlmException(message: String, val retryable: Boolean = true) : IOException(message)

/**
 * Routes each request down the provider order (roleplay-cli's PROVIDER_ORDER) and streams the reply.
 *
 * - Starts from the provider that answered last (sticky), so a working setup stays fast.
 * - A provider that errors before saying anything is skipped and the next one is tried; rate limits,
 *   server errors and timeouts bench it for a minute, bad keys for ten.
 * - Once text has started streaming the request is committed to that provider: a cut-off reply keeps
 *   what arrived instead of restarting somewhere else (same rule as the CLI's "if started: raise").
 */
class LlmRouter(private val config: () -> LlmConfig) {
    data class Result(val text: String, val provider: ProviderKind, val millis: Long)

    private var sticky: ProviderKind? = null
    private val benchedUntil = HashMap<ProviderKind, Long>()

    /** Who would be asked first right now (for the HUD); null when nothing is configured. */
    fun current(): ProviderKind? = candidates().firstOrNull()?.kind

    fun hasProviders(): Boolean = config().usable.isNotEmpty()

    private fun candidates(): List<ProviderSettings> {
        val usable = config().usable
        val now = System.currentTimeMillis()
        val ready = usable.filter { (benchedUntil[it.kind] ?: 0L) <= now }
        val list = ready.ifEmpty { usable }  // everything benched: try anyway rather than go silent
        val s = sticky
        return if (s != null && list.any { it.kind == s }) list.sortedBy { if (it.kind == s) 0 else 1 } else list
    }

    suspend fun stream(
        system: String,
        messages: List<ChatMsg>,
        maxTokens: Int = 160,
        temperature: Double = 0.9,
        onDelta: (String) -> Unit,
    ): Result {
        val tried = candidates()
        if (tried.isEmpty()) throw LlmException("No AI provider set up", retryable = false)
        var last: Exception? = null
        for (p in tried) {
            coroutineContext.ensureActive()
            val t0 = System.currentTimeMillis()
            val sb = StringBuilder()
            try {
                Transport.stream(p, system, messages, maxTokens, temperature) { d ->
                    sb.append(d)
                    onDelta(d)
                }
                if (sb.isBlank()) throw LlmException("${p.kind.id}: empty reply")
                sticky = p.kind
                benchedUntil.remove(p.kind)
                return Result(sb.toString(), p.kind, System.currentTimeMillis() - t0)
            } catch (e: Exception) {
                if (e is kotlinx.coroutines.CancellationException) throw e
                if (sb.isNotBlank()) return Result(sb.toString(), p.kind, System.currentTimeMillis() - t0)
                last = e
                val bench = if (e is LlmException && !e.retryable) 10 * 60_000L else 60_000L
                benchedUntil[p.kind] = System.currentTimeMillis() + bench
                if (sticky == p.kind) sticky = null
            }
        }
        throw last ?: LlmException("All providers failed")
    }

    /** Sends a tiny request through one provider; returns a human-readable status line. */
    suspend fun test(p: ProviderSettings): String {
        val t0 = System.currentTimeMillis()
        return try {
            val sb = StringBuilder()
            Transport.stream(p, "Reply with exactly one word.", listOf(ChatMsg("user", "Say: ready")), 20, 0.0) { sb.append(it) }
            "OK in ${System.currentTimeMillis() - t0} ms: \"${sb.toString().trim().take(40)}\""
        } catch (e: kotlinx.coroutines.CancellationException) {
            throw e
        } catch (e: Exception) {
            "Failed: ${e.message?.take(160) ?: e.javaClass.simpleName}"
        }
    }
}

/** The four wire formats, all streamed over HttpURLConnection + server-sent events. */
internal object Transport {
    suspend fun stream(
        p: ProviderSettings, system: String, messages: List<ChatMsg>, maxTokens: Int, temperature: Double,
        onDelta: (String) -> Unit,
    ) = withContext(Dispatchers.IO) {
        when (p.kind.api) {
            Api.CHAT -> chat(p, system, messages, maxTokens, temperature, onDelta)
            Api.RESPONSES -> {
                var started = false
                try {
                    responses(p, system, messages, maxTokens, temperature) { started = true; onDelta(it) }
                } catch (e: LlmException) {
                    // same as the CLI: a backend that rejects /responses usually serves /chat/completions
                    if (!e.retryable || started) throw e
                    chat(p, system, messages, maxTokens, temperature, onDelta)
                }
            }
            Api.MESSAGES -> messages(p, system, messages, maxTokens, temperature, onDelta)
            Api.GOOGLE -> google(p, system, messages, maxTokens, temperature, onDelta)
        }
    }

    private fun base(p: ProviderSettings) = p.baseUrl.trim().trimEnd('/')

    private suspend fun chat(p: ProviderSettings, system: String, msgs: List<ChatMsg>, max: Int, temp: Double, onDelta: (String) -> Unit) {
        val arr = JSONArray().put(JSONObject().put("role", "system").put("content", system))
        for (m in msgs) arr.put(JSONObject().put("role", m.role).put("content", m.text))
        val body = JSONObject().put("model", p.model).put("messages", arr).put("stream", true)
            .put("max_tokens", max).put("temperature", temp)
        val headers = buildMap {
            if (p.apiKey.isNotBlank()) put("Authorization", "Bearer ${p.apiKey}")
        }
        post("${base(p)}/chat/completions", headers, body) { json ->
            // streamed chunks carry choices[0].delta; a relay that ignores stream=true sends choices[0].message
            val c = json.optJSONArray("choices")?.optJSONObject(0) ?: return@post
            val part = c.optJSONObject("delta") ?: c.optJSONObject("message") ?: return@post
            val t = part.optString("content", "")
            if (t.isNotEmpty() && t != "null") onDelta(t)
        }
    }

    private suspend fun responses(p: ProviderSettings, system: String, msgs: List<ChatMsg>, max: Int, temp: Double, onDelta: (String) -> Unit) {
        val input = JSONArray().put(
            JSONObject().put("role", "developer").put("content", JSONArray().put(JSONObject().put("type", "input_text").put("text", system)))
        )
        for (m in msgs) {
            val type = if (m.role == "assistant") "output_text" else "input_text"
            input.put(JSONObject().put("role", m.role).put("content", JSONArray().put(JSONObject().put("type", type).put("text", m.text))))
        }
        val body = JSONObject().put("model", p.model).put("input", input).put("stream", true).put("max_output_tokens", max)
            .put("store", false)
        post("${base(p)}/responses", mapOf("Authorization" to "Bearer ${p.apiKey}"), body) { json ->
            when (json.optString("type")) {
                "response.output_text.delta" -> json.optString("delta").takeIf { it.isNotEmpty() }?.let(onDelta)
                "response.failed", "error" -> throw LlmException("responses: ${json.optJSONObject("error")?.optString("message") ?: "failed"}")
            }
        }
    }

    private suspend fun messages(p: ProviderSettings, system: String, msgs: List<ChatMsg>, max: Int, temp: Double, onDelta: (String) -> Unit) {
        val arr = JSONArray()
        for (m in msgs) arr.put(JSONObject().put("role", m.role).put("content", m.text))
        val body = JSONObject().put("model", p.model).put("system", system).put("messages", arr).put("max_tokens", max)
            .put("stream", true).put("temperature", temp)
        val headers = buildMap {
            put("anthropic-version", "2023-06-01")
            if (p.kind == ProviderKind.META) put("Authorization", "Bearer ${p.apiKey}") else put("x-api-key", p.apiKey)
            if (p.kind == ProviderKind.JUSTWOKER) put("User-Agent", "Mozilla/5.0")  // as the CLI sends it
        }
        val b = base(p).removeSuffix("/v1")
        post("$b/v1/messages", headers, body) { json ->
            when (json.optString("type")) {
                "content_block_delta" -> json.optJSONObject("delta")?.takeIf { it.optString("type") == "text_delta" }
                    ?.optString("text")?.takeIf { it.isNotEmpty() }?.let(onDelta)
                "error" -> throw LlmException("messages: ${json.optJSONObject("error")?.optString("message") ?: "error"}")
                "message" -> json.optJSONArray("content")?.let { c ->  // non-streamed fallback
                    for (i in 0 until c.length()) c.optJSONObject(i)?.optString("text")?.takeIf { it.isNotEmpty() }?.let(onDelta)
                }
            }
        }
    }

    private suspend fun google(p: ProviderSettings, system: String, msgs: List<ChatMsg>, max: Int, temp: Double, onDelta: (String) -> Unit) {
        val contents = JSONArray()
        for (m in msgs) contents.put(
            JSONObject().put("role", if (m.role == "assistant") "model" else "user")
                .put("parts", JSONArray().put(JSONObject().put("text", m.text)))
        )
        val body = JSONObject()
            .put("systemInstruction", JSONObject().put("parts", JSONArray().put(JSONObject().put("text", system))))
            .put("contents", contents)
            .put("generationConfig", JSONObject().put("maxOutputTokens", max).put("temperature", temp))
        post("${base(p)}/models/${p.model}:streamGenerateContent?alt=sse", mapOf("x-goog-api-key" to p.apiKey), body) { json ->
            val parts = json.optJSONArray("candidates")?.optJSONObject(0)?.optJSONObject("content")?.optJSONArray("parts")
                ?: return@post
            for (i in 0 until parts.length()) {
                val part = parts.optJSONObject(i) ?: continue
                if (part.optBoolean("thought", false)) continue  // thinking models: never show the reasoning
                part.optString("text").takeIf { it.isNotEmpty() }?.let(onDelta)
            }
        }
    }

    /** POSTs JSON and feeds every SSE `data:` payload (or a plain JSON body) to `onEvent`. */
    private suspend fun post(url: String, headers: Map<String, String>, body: JSONObject, onEvent: (JSONObject) -> Unit) {
        val conn = URL(url).openConnection() as HttpURLConnection
        val job = coroutineContext.job
        val hook = job.invokeOnCompletion { conn.disconnect() }  // cancelling the coroutine drops the socket
        try {
            conn.requestMethod = "POST"
            conn.connectTimeout = 8_000
            conn.readTimeout = 25_000
            conn.doOutput = true
            conn.setRequestProperty("Content-Type", "application/json")
            conn.setRequestProperty("Accept", "text/event-stream, application/json")
            for ((k, v) in headers) conn.setRequestProperty(k, v)
            conn.outputStream.use { it.write(body.toString().toByteArray()) }
            val code = conn.responseCode
            if (code !in 200..299) {
                val err = runCatching { conn.errorStream?.bufferedReader()?.readText() }.getOrNull().orEmpty()
                val retryable = code != 401 && code != 403
                throw LlmException("HTTP $code ${Sse.errorMessage(err)}".trim(), retryable)
            }
            val reader = BufferedReader(InputStreamReader(conn.inputStream, Charsets.UTF_8))
            val isSse = conn.contentType?.contains("event-stream") == true
            if (!isSse) {
                val text = reader.readText()
                onEvent(JSONObject(text))
                return
            }
            val parser = Sse()
            while (true) {
                coroutineContext.ensureActive()
                val line = reader.readLine() ?: break
                val data = parser.feed(line) ?: continue
                if (data == "[DONE]") break
                val json = runCatching { JSONObject(data) }.getOrNull() ?: continue
                onEvent(json)
            }
        } catch (e: SocketTimeoutException) {
            throw LlmException("timed out")
        } finally {
            hook.dispose()
            conn.disconnect()
        }
    }
}

/** Minimal server-sent-events framing: joins `data:` lines and emits one payload per blank line. */
class Sse {
    private val buf = StringBuilder()

    /** Feed one line; returns a complete event payload when the event ends (or a one-line `data:`). */
    fun feed(line: String): String? {
        if (line.isEmpty()) {
            if (buf.isEmpty()) return null
            val out = buf.toString()
            buf.setLength(0)
            return out
        }
        if (line.startsWith(":")) return null  // comment / keep-alive
        if (!line.startsWith("data:")) return null  // event:, id:, retry:
        val data = line.removePrefix("data:").removePrefix(" ")
        // most providers send each JSON object on one data line; flush right away when it parses whole
        if (buf.isEmpty() && (data == "[DONE]" || (data.startsWith("{") && data.endsWith("}")))) return data
        if (buf.isNotEmpty()) buf.append('\n')
        buf.append(data)
        return null
    }

    companion object {
        /** Pulls a short message out of a provider's JSON error body. */
        fun errorMessage(body: String): String {
            if (body.isBlank()) return ""
            return runCatching {
                val o = JSONObject(body)
                val e = o.opt("error")
                when (e) {
                    is JSONObject -> e.optString("message", e.toString())
                    is String -> e
                    else -> o.optString("message", body)
                }
            }.getOrDefault(body).take(160)
        }
    }
}

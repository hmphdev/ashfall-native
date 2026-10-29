package com.ashfall.game

import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmConfig
import com.ashfall.game.llm.LlmRouter
import com.ashfall.game.llm.ProviderKind
import com.ashfall.game.llm.ProviderSettings
import kotlinx.coroutines.runBlocking
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Test

/** The router against a local fake of each wire format, including failover. */
class RouterTest {
    private val server = java.net.ServerSocket(0, 16, java.net.InetAddress.getByName("127.0.0.1"))
    private val hits = java.util.Collections.synchronizedList(mutableListOf<String>())
    private val base get() = "http://127.0.0.1:${server.localPort}"
    private val routes = HashMap<String, Pair<Int, String>>()  // path -> status, body

    private fun sse(path: String, vararg events: String) {
        routes[path] = 200 to events.joinToString("") { "$it\n\n" }
    }

    @Before
    fun start() {
        routes["/down/chat/completions"] = 503 to """{"error":{"message":"overloaded"}}"""
        sse("/chat/v1/chat/completions",
            """data: {"choices":[{"delta":{"content":"Hel"}}]}""", """data: {"choices":[{"delta":{"content":"lo"}}]}""", "data: [DONE]")
        sse("/msg/v1/messages",
            "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Hi \"}}",
            "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"there\"}}",
            "data: {\"type\":\"message_stop\"}")
        sse("/g/models/m:streamGenerateContent",
            """data: {"candidates":[{"content":{"parts":[{"text":"hmm","thought":true},{"text":"Yo"}]}}]}""")
        sse("/r/responses",
            """data: {"type":"response.output_text.delta","delta":"Re"}""",
            """data: {"type":"response.output_text.delta","delta":"sp"}""", """data: {"type":"response.completed"}""")
        Thread {
            while (!server.isClosed) {
                val sock = runCatching { server.accept() }.getOrNull() ?: break
                sock.use { s ->
                    val inp = s.getInputStream().bufferedReader()
                    val path = inp.readLine().split(' ')[1].substringBefore('?')
                    var len = 0
                    while (true) {
                        val h = inp.readLine() ?: break
                        if (h.isEmpty()) break
                        if (h.lowercase().startsWith("content-length:")) len = h.substringAfter(':').trim().toInt()
                    }
                    val body = CharArray(len)
                    var got = 0
                    while (got < len) { val n = inp.read(body, got, len - got); if (n < 0) break; got += n }
                    hits += path.removeSuffix("/chat/completions").let { if (it == "/down") it else path }
                    val (code, text) = routes[path] ?: (404 to "{}")
                    val type = if (code == 200) "text/event-stream" else "application/json"
                    val bytes = text.toByteArray()
                    s.getOutputStream().write(("HTTP/1.1 $code X\r\nContent-Type: $type\r\nContent-Length: ${bytes.size}\r\n" +
                        "Connection: close\r\n\r\n").toByteArray() + bytes)
                }
            }
        }.apply { isDaemon = true }.start()
    }

    @After
    fun stop() = server.close()

    private fun run(vararg ps: ProviderSettings): Pair<String, ProviderKind> = runBlocking {
        val r = LlmRouter { LlmConfig(ps.toList()) }.stream("sys", listOf(ChatMsg("user", "hi"))) {}
        r.text to r.provider
    }

    @Test fun chat() = assertEquals("Hello" to ProviderKind.OPENAI, run(ProviderSettings(ProviderKind.OPENAI, "k", "$base/chat/v1", "m")))
    @Test fun messages() = assertEquals("Hi there" to ProviderKind.ANTHROPIC, run(ProviderSettings(ProviderKind.ANTHROPIC, "k", "$base/msg", "m")))
    @Test fun googleSkipsThoughts() = assertEquals("Yo" to ProviderKind.GOOGLE, run(ProviderSettings(ProviderKind.GOOGLE, "k", "$base/g", "m")))
    @Test fun responses() = assertEquals("Resp" to ProviderKind.META, run(ProviderSettings(ProviderKind.META, "k", "$base/r", "m")))

    @Test
    fun failsOverToTheNextProvider() {
        val r = run(ProviderSettings(ProviderKind.XINI, "k", "$base/down", "m"), ProviderSettings(ProviderKind.OPENAI, "k", "$base/chat/v1", "m"))
        assertEquals("Hello" to ProviderKind.OPENAI, r)
        assertEquals(listOf("/down", "/chat/v1/chat/completions"), hits)
    }
}

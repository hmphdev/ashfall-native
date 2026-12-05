package com.ashfall.game.llm

/**
 * The LLM backends, mirroring roleplay-cli's providers/registry.py and .env.example: the same names,
 * defaults, environment keys and PROVIDER_ORDER, so a roleplay-cli `.env` can be pasted in as-is
 * (except Zen: this build goes through OpenCode Go instead).
 *
 * `api` is the wire format: OpenAI chat completions, OpenAI Responses, Anthropic Messages or Google
 * generateContent. Unlike the CLI (which locks onto the first configured provider at launch), the
 * game routes every request down the order and fails over on errors, rate limits and timeouts.
 */
enum class Api { CHAT, RESPONSES, MESSAGES, GOOGLE }

enum class ProviderKind(
    val id: String,
    val label: String,
    val api: Api,
    val defaultBaseUrl: String,
    val defaultModel: String,
    val needsKey: Boolean = true,
    /** .env names: key, base url, model (first match wins). */
    val keyEnv: List<String>,
    val baseEnv: String?,
    val modelEnv: String,
) {
    GO("go", "OpenCode Go", Api.CHAT, "https://opencode.ai/inference/go/openai/v1", "deepseek-v4.1-flash",
        keyEnv = listOf("OPENCODE_API_KEY"), baseEnv = "GO_BASE_URL", modelEnv = "GO_MODEL"),
    META("meta", "Meta Model API", Api.RESPONSES, "https://api.meta.ai/v1", "muse-spark-1.3-contributor",
        keyEnv = listOf("META_API_KEY", "MODEL_API_KEY"), baseEnv = "META_BASE_URL", modelEnv = "META_MODEL"),
    OPENAI("openai", "OpenAI", Api.CHAT, "https://api.openai.com/v1", "gpt-4o-mini",
        keyEnv = listOf("OPENAI_API_KEY"), baseEnv = null, modelEnv = "OPENAI_MODEL"),
    XINI("xini", "Xinjianya relay", Api.CHAT, "https://new.xinjianya.top/v1", "grok-4.6",
        keyEnv = listOf("XINI_API_KEY"), baseEnv = "XINI_BASE_URL", modelEnv = "XINI_MODEL"),
    GOOGLE("google", "Google Gemini", Api.GOOGLE, "https://generativelanguage.googleapis.com/v1beta", "gemini-3.5-flash-lite",
        keyEnv = listOf("GOOGLE_API_KEY", "GEMINI_API_KEY"), baseEnv = "GOOGLE_BASE_URL", modelEnv = "GOOGLE_MODEL"),
    JUSTWOKER("justwoker", "JustDoWork relay", Api.MESSAGES, "https://api.justwoker.icu", "gpt-5.6-sol",
        keyEnv = listOf("JUSTWOKER_API_KEY"), baseEnv = "JUSTWOKER_BASE_URL", modelEnv = "JUSTWOKER_MODEL"),
    SEEKAI("seekai", "SeekAI relay", Api.CHAT, "https://seekai.cc/v1", "glm-5.3-flash",
        keyEnv = listOf("SEEKAI_API_KEY"), baseEnv = "SEEKAI_BASE_URL", modelEnv = "SEEKAI_MODEL"),
    ANTHROPIC("anthropic", "Anthropic", Api.MESSAGES, "https://api.anthropic.com", "claude-3-5-haiku-latest",
        keyEnv = listOf("ANTHROPIC_API_KEY"), baseEnv = null, modelEnv = "ANTHROPIC_MODEL"),
    OLLAMA("ollama", "Ollama (local / LAN)", Api.CHAT, "http://localhost:11434/v1", "qwen2.5:7b", needsKey = false,
        keyEnv = emptyList(), baseEnv = "OLLAMA_BASE_URL", modelEnv = "OLLAMA_MODEL"),
    CUSTOM("custom", "Custom (OpenAI-compatible)", Api.CHAT, "", "",
        keyEnv = listOf("CUSTOM_API_KEY"), baseEnv = "CUSTOM_BASE_URL", modelEnv = "CUSTOM_MODEL");

    companion object {
        fun byId(id: String): ProviderKind? = entries.firstOrNull { it.id == id.trim().lowercase() }

        /** roleplay-cli's default PROVIDER_ORDER (custom last). */
        val DEFAULT_ORDER = listOf(GO, META, OPENAI, XINI, GOOGLE, JUSTWOKER, SEEKAI, ANTHROPIC, OLLAMA, CUSTOM)
    }
}

data class ProviderSettings(
    val kind: ProviderKind,
    val apiKey: String = "",
    val baseUrl: String = kind.defaultBaseUrl,
    val model: String = kind.defaultModel,
    /** A small, fast model on the same endpoint used only for ghost-text completion;
     *  blank = the main model does that too (slower, but works). */
    val fastModel: String = "",
    val enabled: Boolean = true,
    /** Ollama has no key, so "configured" means its URL or model was changed or it was imported. */
    val touched: Boolean = false,
) {
    /** Ready to be tried: switched on, has what it needs. Ollama only once you set it up. */
    val usable: Boolean
        get() = enabled && baseUrl.isNotBlank() && model.isNotBlank() &&
            (if (kind.needsKey) apiKey.isNotBlank() else touched)
}

data class LlmConfig(val providers: List<ProviderSettings>) {
    /** In routing order. */
    val usable: List<ProviderSettings> get() = providers.filter { it.usable }

    fun with(updated: ProviderSettings) = LlmConfig(providers.map { if (it.kind == updated.kind) updated else it })

    fun move(kind: ProviderKind, delta: Int): LlmConfig {
        val list = providers.toMutableList()
        val i = list.indexOfFirst { it.kind == kind }
        val j = (i + delta).coerceIn(0, list.lastIndex)
        if (i < 0 || i == j) return this
        list.add(j, list.removeAt(i))
        return LlmConfig(list)
    }

    companion object {
        fun defaults() = LlmConfig(ProviderKind.DEFAULT_ORDER.map { ProviderSettings(it) })
    }
}

/**
 * Reads a roleplay-cli style `.env` (KEY=VALUE lines, # comments, optional quotes) into a config.
 * Only provider keys and PROVIDER_ORDER are taken; everything else in the file (Telegram, TTS, ...)
 * is ignored and never stored.
 */
object EnvImport {
    fun parse(text: String): Map<String, String> {
        val out = LinkedHashMap<String, String>()
        for (raw in text.lineSequence()) {
            var line = raw.trim()
            if (line.isEmpty() || line.startsWith("#")) continue
            if (line.startsWith("export ")) line = line.removePrefix("export ").trim()
            val eq = line.indexOf('=')
            if (eq <= 0) continue
            val key = line.substring(0, eq).trim()
            var value = line.substring(eq + 1).trim()
            if (value.length >= 2 && (value[0] == '"' || value[0] == '\'') && value.last() == value[0]) {
                value = value.substring(1, value.length - 1)
            } else {
                val hash = value.indexOf(" #")
                if (hash >= 0) value = value.substring(0, hash).trim()
            }
            out[key] = value
        }
        return out
    }

    /** Applies the .env on top of `base`; returns the new config and how many providers got a key. */
    fun apply(base: LlmConfig, text: String): Pair<LlmConfig, Int> {
        val env = parse(text)
        var count = 0
        var providers = base.providers.map { p ->
            val k = p.kind
            val key = k.keyEnv.firstNotNullOfOrNull { env[it]?.takeIf(String::isNotBlank) }
            val baseUrl = k.baseEnv?.let { env[it]?.takeIf(String::isNotBlank)?.trimEnd('/') }
            val model = env[k.modelEnv]?.takeIf(String::isNotBlank)
            if (key == null && baseUrl == null && model == null) return@map p
            if (key != null) count++
            p.copy(apiKey = key ?: p.apiKey, baseUrl = baseUrl ?: p.baseUrl, model = model ?: p.model, touched = true)
        }
        env["PROVIDER_ORDER"]?.let { order ->
            val wanted = order.split(',').mapNotNull { ProviderKind.byId(it) }
            if (wanted.isNotEmpty()) {
                val first = wanted.mapNotNull { k -> providers.firstOrNull { it.kind == k } }
                providers = first + providers.filter { it.kind !in wanted }
            }
        }
        return LlmConfig(providers) to count
    }
}

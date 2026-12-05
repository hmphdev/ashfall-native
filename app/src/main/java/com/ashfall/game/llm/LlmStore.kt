package com.ashfall.game.llm

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/**
 * Provider settings, persisted in app-private storage ("ashfall_llm", excluded from cloud backup in
 * res/xml). Keys never leave the phone except to the provider they belong to.
 */
class LlmStore(context: Context) {
    private val prefs = context.getSharedPreferences(FILE, Context.MODE_PRIVATE)

    fun load(): LlmConfig {
        val raw = prefs.getString(KEY_CONFIG, null) ?: return LlmConfig.defaults()
        return runCatching { decode(raw) }.getOrElse { LlmConfig.defaults() }
    }

    fun save(config: LlmConfig) {
        prefs.edit().putString(KEY_CONFIG, encode(config)).apply()
    }

    companion object {
        const val FILE = "ashfall_llm"
        private const val KEY_CONFIG = "config"

        fun encode(config: LlmConfig): String = JSONArray().apply {
            for (p in config.providers) put(JSONObject().apply {
                put("id", p.kind.id)
                put("key", p.apiKey)
                put("base", p.baseUrl)
                put("model", p.model)
                put("fast", p.fastModel)
                put("on", p.enabled)
                put("touched", p.touched)
            })
        }.toString()

        fun decode(raw: String): LlmConfig {
            val arr = JSONArray(raw)
            val seen = mutableListOf<ProviderSettings>()
            for (i in 0 until arr.length()) {
                val o = arr.getJSONObject(i)
                val kind = ProviderKind.byId(o.optString("id")) ?: continue
                if (seen.any { it.kind == kind }) continue
                seen += ProviderSettings(
                    kind,
                    apiKey = o.optString("key"),
                    baseUrl = o.optString("base", kind.defaultBaseUrl),
                    model = o.optString("model", kind.defaultModel),
                    fastModel = o.optString("fast"),
                    enabled = o.optBoolean("on", true),
                    touched = o.optBoolean("touched", false),
                )
            }
            // providers added in later versions join at the end
            val missing = ProviderKind.DEFAULT_ORDER.filter { k -> seen.none { it.kind == k } }.map { ProviderSettings(it) }
            return LlmConfig(seen + missing)
        }
    }
}

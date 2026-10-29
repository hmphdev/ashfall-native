package com.ashfall.game

import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.EnvImport
import com.ashfall.game.llm.LlmConfig
import com.ashfall.game.llm.ProviderKind
import com.ashfall.game.llm.Sse
import com.ashfall.game.talk.CampaignStore
import com.ashfall.game.talk.CampaignWriter
import com.ashfall.game.talk.Conversation
import com.ashfall.game.talk.NpcBrain
import com.ashfall.game.talk.PeopleWriter
import com.ashfall.game.talk.isKeeper
import com.ashfall.game.game.TalkTarget
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TalkTest {
    @Test
    fun envImportReadsRoleplayCliKeysAndOrder() {
        val env = """
            # comment
            OPENCODE_API_KEY=zk
            XINI_API_KEY="xk"
            XINI_MODEL=grok-4.6
            JUSTWOKER_API_KEY=jk  # trailing comment
            PROVIDER_ORDER=xini,justwoker,go
            TELEGRAM_BOT_TOKEN=secret
        """.trimIndent()
        val (cfg, n) = EnvImport.apply(LlmConfig.defaults(), env)
        assertEquals(3, n)
        assertEquals(listOf(ProviderKind.XINI, ProviderKind.JUSTWOKER, ProviderKind.GO), cfg.usable.map { it.kind })
        assertEquals("xk", cfg.providers.first { it.kind == ProviderKind.XINI }.apiKey)
        assertEquals("jk", cfg.providers.first { it.kind == ProviderKind.JUSTWOKER }.apiKey)
    }

    @Test
    fun ollamaNeedsSettingUpBeforeItIsTried() {
        assertTrue(LlmConfig.defaults().usable.isEmpty())
        val (cfg, _) = EnvImport.apply(LlmConfig.defaults(), "OLLAMA_BASE_URL=http://192.168.1.5:11434/v1")
        assertEquals(listOf(ProviderKind.OLLAMA), cfg.usable.map { it.kind })
    }

    @Test
    fun sseJoinsAndSplitsEvents() {
        val sse = Sse()
        assertEquals("""{"a":1}""", sse.feed("""data: {"a":1}"""))
        assertEquals(null, sse.feed(""))
        assertEquals(null, sse.feed("event: x"))
        assertEquals(null, sse.feed("data: {\"b\":"))
        assertEquals(null, sse.feed("data: 2}"))
        assertEquals("{\"b\":\n2}", sse.feed(""))
        assertEquals("[DONE]", sse.feed("data: [DONE]"))
    }

    @Test
    fun replyParsingKeepsOnlySpeechAndSuggestions() {
        val r = NpcBrain.Reply.parse("Pip: *grins* \"Rain's coming.\" Stay close.\n>> Where to? | I'm fine | Bye")
        assertEquals("Rain's coming.\" Stay close.".replace("\"", "").let { "Rain's coming. Stay close." }, r.line.replace("\"", ""))
        assertEquals(listOf("Where to?", "I'm fine", "Bye"), r.suggestions)
    }

    @Test
    fun historyAlwaysStartsWithUserAndAlternates() {
        val n = Conversation.normalise(listOf(ChatMsg("assistant", "hi"), ChatMsg("user", "a"), ChatMsg("user", "b"),
            ChatMsg("assistant", "c"), ChatMsg("user", "")))
        assertEquals(listOf("user", "assistant"), n.map { it.role })
        assertEquals("a\nb", n[0].text)
    }

    @Test
    fun offlineCampaignFillsEverythingFromAnswers() {
        val c = CampaignWriter.offlineFor(mapOf("name" to "Wren", "who" to "Surprise me"))
        assertEquals("Wren", c.player.name)
        assertFalse(c.player.who.equals("Surprise me", true))
        assertTrue(c.keeper.name.isNotBlank())
        assertTrue(c.lore.contains("embers"))
        // round trip through storage
        val back = CampaignStore.decode(CampaignStore.encode(c))
        assertEquals(c, back)
    }

    @Test
    fun llmCampaignJsonIsReadAndChatterIgnored() {
        val reply = "Sure!\n```json\n" + """{"title":"Embers","premise":"p","tone":"t","lore":"l","player":{"name":"A","who":"b","why":"c","seeking":"d"},
            "keeper":{"name":"Tilly","personality":"x","background":"y","knows":"k","greeting":"hey"}}""" + "\n```"
        val c = CampaignStore.decode(CampaignWriter.extractJson(reply)!!)
        assertEquals("Tilly", c.keeper.name)
        assertEquals("hey", c.keeper.greeting)
        assertEquals("l", c.lore)
    }

    @Test
    fun offlinePeopleAreStableAndFitWhereTheyLive() {
        val t = TalkTarget.parse("123:4|bram|blacksmith|Oakford|village|PLAINS|3.5")!!
        assertEquals("bram", t.mesh)
        assertEquals(3.5f, t.metres)
        val a = PeopleWriter.offline(t)
        val b = PeopleWriter.offline(t)
        assertEquals(a, b)
        assertTrue(a.background.contains("Oakford"))
        assertTrue(a.background.contains("blacksmith"))
        val keeper = TalkTarget.parse("9:1|mara|keeper of the Ashfall fire|Ashfall|village|PLAINS")!!
        assertTrue(keeper.isKeeper())
        assertFalse(t.isKeeper())
    }
}

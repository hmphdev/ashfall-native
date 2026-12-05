package com.ashfall.game

import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.EnvImport
import com.ashfall.game.llm.LlmConfig
import com.ashfall.game.llm.ProviderKind
import com.ashfall.game.llm.Sse
import com.ashfall.game.talk.CampaignStore
import com.ashfall.game.talk.CampaignWriter
import com.ashfall.game.talk.Conversation
import com.ashfall.game.talk.LoreWriter
import com.ashfall.game.talk.NpcBrain
import com.ashfall.game.talk.PeopleWriter
import com.ashfall.game.talk.PersonInfo
import com.ashfall.game.talk.PlayerInfo
import com.ashfall.game.talk.Campaign
import com.ashfall.game.talk.WorldFacts
import com.ashfall.game.talk.WorldLore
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
    fun offlineCampaignCarriesTheBriefAsTheWhy() {
        val facts = WorldFacts.parse("home|Ashfall|lands|PLAINS;FOREST;DESERT|places|village;city;ruins")
        val c = CampaignWriter.offline("Wren, a mapmaker following a letter", facts)
        assertEquals("Wren, a mapmaker following a letter", c.player.why)
        assertFalse(c.player.name.isBlank())
        assertFalse(c.player.who.equals("Surprise me", true))
        assertTrue(c.keeper.name.isNotBlank())
        assertTrue(c.lore.ages.isNotEmpty())
        assertTrue(c.lore.cultures.isNotEmpty())
        assertTrue(c.spine.isNotBlank())
        // round trip through storage
        val back = CampaignStore.decode(CampaignStore.encode(c))
        assertEquals(c, back)
    }

    @Test
    fun loreJsonDecodesWithChatterIgnored() {
        val lore = """{"world":"the long roads","ages":[{"name":"The Age of Roads","span":"long ago",
            "happened":"roads were cut","ended":"the rich forgot"}],
            "magic":{"rules":"small workings","cost":"a day's walk","who":"anyone"},
            "shrines":"stone rings",
            "cultures":[{"name":"the settled","lands":["PLAINS","FOREST"],"values":"debts","living":"fields",
            "accounts":[{"event":"The Age of Roads","claim":"we cut them","skew":"pride"}],"gossip":["a stranger asks about maps"]}],
            "figures":[{"name":"the Toll-Keeper","alive":false,"note":"drowned"}],
            "present":{"everyone":"roads are thin","conflict":"tolls unpaid","tension":["carts travel armed"]},
            "secrets":[{"what":"the toll was paid","who":"an old clerk","price":"their kin's word"}]}"""
        val l = WorldLore.decode(LoreWriter.extractJson("chatter $lore trailing")!!)
        assertEquals("the long roads", l.world)
        assertEquals(1, l.ages.size)
        assertEquals("The Age of Roads", l.ages[0].name)
        assertEquals(listOf("PLAINS", "FOREST"), l.cultures[0].lands)
        assertEquals("we cut them", l.cultures[0].accounts[0].claim)
        assertEquals("tolls unpaid", l.present.conflict)
        assertEquals("the toll was paid", l.secrets[0].what)
        // the campaign round-trips the lore whole
        val c = Campaign("T", "p", "tone", PlayerInfo("A", "b", "c", "d"), PersonInfo("K", "x", "y"), spine = "s", lore = l)
        assertEquals(l, CampaignStore.decode(CampaignStore.encode(c)).lore)
    }

    @Test
    fun llmCampaignJsonIsReadAndChatterIgnored() {
        val reply = "Sure!\n```json\n" + """{"title":"Embers","premise":"p","tone":"t","spine":"s","lore":{"world":"w","present":{"everyone":"e"}},
            "player":{"name":"A","who":"b","why":"c","seeking":"d"},
            "keeper":{"name":"Tilly","personality":"x","background":"y","knows":"k","greeting":"hey"}}""" + "\n```"
        val c = CampaignStore.decode(LoreWriter.extractJson(reply)!!)
        assertEquals("Tilly", c.keeper.name)
        assertEquals("hey", c.keeper.greeting)
        assertEquals("e", c.lore.present.everyone)
        assertEquals("s", c.spine)
    }

    @Test
    fun offlinePeopleAreStableAndFitWhereTheyLive() {
        val t = TalkTarget.parse("123:4|bram|blacksmith|Oakford|village|PLAINS|3.5")!!
        assertEquals("bram", t.mesh)
        assertEquals(3.5f, t.metres)
        val lore = WorldLore(cultures = listOf(
            WorldLore.Culture("the settled", listOf("PLAINS"), "debts", "fields",
                listOf(WorldLore.Account("The Age of Roads", "we cut them", "pride")), listOf("a stranger asks after maps")),
        ))
        val c = Campaign("T", "p", "tone", PlayerInfo("A", "b", "c", "d"), PersonInfo("K", "x", "y"), lore = lore)
        val a = PeopleWriter.offline(c, t)
        val b = PeopleWriter.offline(c, t)
        assertEquals(a, b)
        assertTrue(a.background.contains("Oakford"))
        assertTrue(a.background.contains("blacksmith"))
        assertTrue(a.beliefs.contains("we cut them"))
        assertTrue(a.gossip.isNotBlank())
        val keeper = TalkTarget.parse("9:1|mara|keeper of the fire|Ashfall|village|PLAINS")!!
        assertTrue(keeper.isKeeper())
        assertFalse(t.isKeeper())
    }
}

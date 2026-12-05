package com.ashfall.game.talk

import com.ashfall.game.llm.LlmRouter
import kotlin.random.Random

/**
 * The starting game: one freeform brief from the player (or none), then the whole world is
 * written. There is no interview and no preset answers — a player who writes nothing gets a
 * fully random world, and a player who writes something gets their wish woven around, never
 * obeyed like a checklist (the storyteller keeps authorship of the world and the traveller's
 * own identity).
 */
class CampaignWriter(private val router: LlmRouter) {

    /** Writes the campaign with the LLM; falls back to the local writer if no provider answers usefully. */
    suspend fun write(brief: String, facts: WorldFacts, onProgress: (String) -> Unit): Campaign {
        if (!router.hasProviders()) return offline(brief, facts)
        return try {
            val r = LoreWriter(router).write(brief, facts, onProgress)
            // the opening JSON is the campaign's own shape (title, premise, tone, spine, player,
            // keeper) with the lore merged in from the three passes
            complete(CampaignStore.decode(r.opening.toString()).copy(lore = r.lore), brief, facts)
        } catch (e: kotlinx.coroutines.CancellationException) {
            throw e
        } catch (e: Exception) {
            onProgress("The storyteller is away; improvising…")
            offline(brief, facts)
        }
    }

    /** Fills anything the model left out. */
    private fun complete(c: Campaign, brief: String, facts: WorldFacts): Campaign {
        val off = offline(brief, facts, Random(c.title.hashCode()))
        val player = PlayerInfo(
            c.player.name.ifBlank { off.player.name }, c.player.who.ifBlank { off.player.who },
            c.player.why.ifBlank { off.player.why }, c.player.seeking.ifBlank { off.player.seeking },
        )
        val k = c.keeper
        val keeper = PersonInfo(k.name.ifBlank { off.keeper.name }, k.personality.ifBlank { off.keeper.personality },
            k.background.ifBlank { off.keeper.background }, k.knows.ifBlank { off.keeper.knows }, k.greeting.ifBlank { off.keeper.greeting })
        return c.copy(player = player, keeper = keeper, premise = c.premise.ifBlank { off.premise },
            tone = c.tone.ifBlank { off.tone }, spine = c.spine.ifBlank { off.spine },
            title = c.title.ifBlank { off.title }, lore = c.lore.takeIf { it.ages.isNotEmpty() && it.cultures.isNotEmpty() } ?: off.lore)
    }

    companion object {
        /** A small local writer for when no AI is set up: names drawn from the brief's seed, the
         *  lands split over three peoples at runtime — nothing about the world is baked in here.
         *  The brief steers what it can (a name or a want, if the text carries one); the rest is rolled. */
        fun offline(brief: String, facts: WorldFacts, rng: Random = Random(brief.hashCode())): Campaign {
            val want = brief.trim()
            val home = facts.home.ifBlank { "the village" }
            val tone = listOf("Cozy", "Mysterious", "Adventurous").random(rng)
            val player = PlayerInfo(
                listOf("Wren", "Ash", "Tamsin", "Juno", "Ilya", "Rue").random(rng),
                "a stranger the road brought",
                want.ifBlank { listOf("following a letter", "running from something", "looking for someone").random(rng) },
                listOf("a way home", "the truth about this land", "somewhere to belong").random(rng),
            )
            val keeper = PersonInfo(
                listOf("Mara", "Odile", "Vesna", "Hild").random(rng),
                "warm, dry and unhurried, with a long memory",
                "has kept the village fire all her life and watched the roads thin out",
                "$home, the road that brought you, and which way the weather turns",
                "So you're the one the road brought. Sit a while by the fire.",
            )
            val lands = facts.lands.ifEmpty { listOf("the country") }
            val groups = listOf(
                lands.filterIndexed { i, _ -> i % 3 == 0 }, lands.filterIndexed { i, _ -> i % 3 == 1 },
                lands.filterIndexed { i, _ -> i % 3 == 2 },
            ).filter { it.isNotEmpty() }
            val cultures = groups.mapIndexed { n, g ->
                WorldLore.Culture(
                    listOf("the settled", "the hill folk", "the far folk", "the old families", "the road people")[n % 5],
                    g,
                    "keep to their own and pay their debts",
                    "a hard living from ${listOf("field", "flock", "fish").random(rng)} and trade",
                    listOf(
                        WorldLore.Account("The Age of Roads", "the roads were cut by their own grandparents, who are owed for it", "pride"),
                        WorldLore.Account("The Thinning", "the roads failed because the lowlands stopped paying their toll", "blame"),
                    ),
                    listOf("a stranger was seen asking after old maps", "the shrine-keeper's light burns late"),
                )
            }
            val lore = WorldLore(
                world = "the long roads",
                ages = listOf(
                    WorldLore.Age("The Age of Roads", "two or three lifetimes ago",
                        "the land was settled and the long roads were cut between its peoples",
                        "the roads made the villages rich, and the rich forgot who cut them"),
                    WorldLore.Age("The Thinning", "in living memory",
                        "the roads went uncared-for and traffic fell away; villages turned inward",
                        "strangers are news now, and news travels slowly"),
                ),
                magic = WorldLore.Magic(
                    "small workings: a charm against rot, a fire that takes a word to light - nothing that raises the dead or moves mountains",
                    "a working takes from the body what a hard day's walk would",
                    "anyone may learn the small workings; the deeper ones are family secrets",
                ),
                shrines = "old stone shrines stand where the roads cross; nobody remembers who raised them, and travellers still touch them as they pass",
                cultures = cultures,
                figures = listOf(WorldLore.Figure("the Toll-Keeper", false,
                    "said to have drowned in the flood season; the low folk still swear she walks")),
                present = WorldLore.Present(
                    "the roads are thinner than they were, and strangers are news",
                    "the passes argue over who owes the old road-toll, and it has not been settled in a generation",
                    listOf("carts travel armed", "villagers count strangers", "no one cuts the roads anymore"),
                ),
                secrets = listOf(WorldLore.Secret(
                    "the toll was paid, in full, the year before the flood; someone kept it",
                    "an old toll-clerk or a shrine-keeper", "admitting it makes their kin liars")),
            )
            return Campaign(
                "The Long Roads",
                "You arrive at $home, ${player.why}, hoping to find ${player.seeking}. The village is wary of " +
                    "strangers and busy with its own affairs, and the keeper of the fire seems to know more than she says.",
                tone, player, keeper,
                spine = "You came to $home ${player.why}, looking for ${player.seeking}; nobody here owes you an answer.",
                lore = lore,
            )
        }
    }
}

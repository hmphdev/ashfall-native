package com.ashfall.game.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.roundToInt

/**
 * The shared parts every screen is built from.
 *
 * One idea, applied everywhere: a *group* is a rounded card of rows separated by hairlines, the way
 * the Settings app does it. A *pill* is one choice in a row of choices. An *action* is either filled
 * (one per screen) or quiet. Nothing has a visible box around it except the groups.
 */

// ---------------------------------------------------------------------------------------------
// Pressable base
// ---------------------------------------------------------------------------------------------

/**
 * Every tappable thing goes through here: the press scales the surface down a hair and springs back,
 * with a light tap of haptics. The indication is left null because the scale *is* the feedback.
 */
@Composable
internal fun Pressable(
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    role: Role = Role.Button,
    scaleTo: Float = 0.97f,
    haptic: Boolean = true,
    content: @Composable () -> Unit,
) {
    val haptics = LocalHapticFeedback.current
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(
        if (pressed && enabled) scaleTo else 1f,
        spring(dampingRatio = Spring.DampingRatioLowBouncy, stiffness = Spring.StiffnessMediumLow),
        label = "press",
    )
    Box(
        modifier
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .clickable(
                interactionSource = interaction,
                indication = null,
                enabled = enabled,
                role = role,
                onClick = {
                    if (haptic) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                    onClick()
                },
            ),
    ) { content() }
}

// ---------------------------------------------------------------------------------------------
// Pills and buttons
// ---------------------------------------------------------------------------------------------

/**
 * One choice in a row of choices. [on] fills it with the accent and puts dark text inside, which is
 * how you can tell at a glance what's selected without reading anything. [onClick] is last so a
 * trailing lambda works.
 */
@Composable
fun Pill(label: String, on: Boolean, modifier: Modifier = Modifier, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = Ash.chipShape
    val bg by animateColorAsState(if (on) Ash.Accent else Ash.PanelHigher, tween(160), label = "pill-bg")
    Pressable(onClick = onClick, modifier = modifier, enabled = enabled && !on, scaleTo = 0.94f) {
        BasicText(
            label,
            style = if (on) Ash.button.copy(color = Ash.onAccent, fontWeight = FontWeight.SemiBold) else Ash.button,
            maxLines = 1,
            modifier = Modifier
                .clip(shape)
                .background(bg, shape)
                .border(1.dp, if (on) Color.Transparent else Ash.Hairline, shape)
                .padding(horizontal = 14.dp, vertical = 9.dp),
        )
    }
}

/** A quiet pill: for actions that shouldn't compete with the primary one (CANCEL, DONE). */
@Composable
fun Chip(label: String, modifier: Modifier = Modifier, accent: Boolean = false,
         danger: Boolean = false, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = Ash.chipShape
    val bg = when {
        accent -> Ash.Accent
        danger -> Ash.Danger.copy(alpha = 0.16f)
        else -> Ash.PanelHigh
    }
    Pressable(onClick = onClick, modifier = modifier, enabled = enabled, scaleTo = 0.96f) {
        BasicText(
            label,
            style = when {
                accent -> Ash.button.copy(color = Ash.onAccent, fontWeight = FontWeight.SemiBold)
                danger -> Ash.button.copy(color = Ash.Danger)
                else -> Ash.button
            },
            maxLines = 1,
            modifier = Modifier
                .clip(shape)
                .background(bg, shape)
                .border(1.dp, if (accent) Color.Transparent else if (danger) Ash.Danger.copy(alpha = 0.3f) else Ash.Hairline, shape)
                .padding(horizontal = 14.dp, vertical = 9.dp),
        )
    }
}

/**
 * The one filled action on a screen. [note] is the quiet line under the label that says what it will
 * do ("3 of 7 embers · Ashfall"). [loading] swaps the label for a spinner.
 */
@Composable
fun PrimaryButton(title: String, note: String?, modifier: Modifier = Modifier,
                  loading: Boolean = false, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = Ash.card
    Pressable(onClick = onClick, modifier = modifier.fillMaxWidth(), enabled = enabled && !loading, scaleTo = 0.98f) {
        Row(
            Modifier
                .clip(shape)
                .background(if (loading || !enabled) Ash.PanelHigh else Ash.Accent, shape)
                .heightIn(min = 58.dp)
                .padding(horizontal = 20.dp, vertical = 13.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (loading) {
                Spinner(size = 18.dp, color = Ash.Accent)
                Spacer(Modifier.width(14.dp))
            }
            Column(Modifier.weight(1f)) {
                BasicText(
                    title,
                    style = Ash.prominent.copy(color = if (loading || !enabled) Ash.Paper.copy(alpha = 0.85f) else Ash.onAccent),
                    maxLines = 1,
                )
                if (note != null) BasicText(
                    note,
                    style = Ash.prominentNote.copy(
                        color = if (loading || !enabled) Ash.Faint else Ash.onAccentQuiet,
                        lineHeight = 16.sp,
                    ),
                    maxLines = 2,
                )
            }
            if (!loading) BasicText("›", style = Ash.prominent.copy(fontSize = 22.sp, color = Ash.onAccentQuiet))
        }
    }
}

/** A quiet full-width action, the second-most important thing on a screen. */
@Composable
fun GhostButton(label: String, modifier: Modifier = Modifier, danger: Boolean = false,
                note: String? = null, enabled: Boolean = true, onClick: () -> Unit) {
    val shape = Ash.card
    Pressable(onClick = onClick, modifier = modifier.fillMaxWidth(), enabled = enabled, scaleTo = 0.98f) {
        Row(
            Modifier
                .clip(shape)
                .background(if (danger) Ash.Danger.copy(alpha = 0.12f) else Ash.PanelHigh, shape)
                .border(1.dp, if (danger) Ash.Danger.copy(alpha = 0.28f) else Ash.Hairline, shape)
                .heightIn(min = 50.dp)
                .padding(horizontal = 18.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(Modifier.weight(1f)) {
                BasicText(
                    label,
                    style = if (danger) Ash.action.copy(color = Ash.Danger) else Ash.action,
                    maxLines = 1,
                )
                if (note != null) BasicText(note, style = Ash.footnote, maxLines = 2)
            }
        }
    }
}

/** A round icon button for the HUD (menu, map). */
@Composable
fun HudButton(glyph: String, label: String, modifier: Modifier = Modifier,
              accent: Boolean = false, onClick: () -> Unit) {
    Pressable(onClick = onClick, modifier = modifier, scaleTo = 0.9f, haptic = false) {
        Box(
            Modifier
                .size(44.dp)
                .clip(CircleShape)
                .background(if (accent) Ash.Accent.copy(alpha = 0.9f) else Ash.Glass)
                .border(1.dp, if (accent) Color.Transparent else Ash.GlassStroke, CircleShape),
            contentAlignment = Alignment.Center,
        ) {
            BasicText(
                glyph,
                style = if (accent) Ash.prominent.copy(fontSize = 17.sp)
                else Ash.caption.copy(textAlign = TextAlign.Center),
            )
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Groups and rows
// ---------------------------------------------------------------------------------------------

/**
 * A rounded card of rows, the way the Settings app does it. [content] is the rows themselves:
 * [GroupRow], [GroupSeparator] and [GroupCustom], in order.
 */
@Composable
fun Group(modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier
            .fillMaxWidth()
            .clip(Ash.card)
            .background(Ash.PanelHigh)
            .border(1.dp, Ash.Hairline, Ash.card),
        content = content,
    )
}

/**
 * One row in a [Group]: a label, an optional value, an optional note, and an optional chevron.
 * [onClick] makes the whole row pressable.
 */
@Composable
fun GroupRow(
    label: String,
    modifier: Modifier = Modifier,
    value: String? = null,
    note: String? = null,
    enabled: Boolean = true,
    chevron: Boolean = false,
    leading: (@Composable () -> Unit)? = null,
    trailing: (@Composable () -> Unit)? = null,
    onClick: (() -> Unit)? = null,
) {
    val body = @Composable {
        Row(
            Modifier
                .fillMaxWidth()
                .padding(horizontal = 16.dp, vertical = 13.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (leading != null) {
                leading()
                Spacer(Modifier.width(14.dp))
            }
            Column(Modifier.weight(1f)) {
                BasicText(label, style = Ash.action.copy(color = if (enabled) Ash.Paper else Ash.Faint))
                if (note != null) BasicText(note, style = Ash.footnote, maxLines = 2)
            }
            if (value != null) {
                Spacer(Modifier.width(10.dp))
                BasicText(
                    value,
                    style = if (enabled) Ash.chip.copy(color = Ash.Accent) else Ash.footnote,
                    maxLines = 1,
                )
            }
            if (trailing != null) {
                Spacer(Modifier.width(10.dp))
                trailing()
            } else if (chevron && onClick != null) {
                Spacer(Modifier.width(6.dp))
                BasicText("›", style = Ash.chip.copy(color = Ash.Faint, fontSize = 17.sp))
            }
        }
    }
    if (onClick != null) {
        Pressable(onClick = onClick, modifier = modifier.fillMaxWidth(), enabled = enabled, haptic = false) { body() }
    } else {
        Box(modifier.fillMaxWidth()) { body() }
    }
}

/** A row whose trailing side is a control: a toggle, a segmented choice, a custom slot. */
@Composable
fun GroupControlRow(
    label: String,
    modifier: Modifier = Modifier,
    note: String? = null,
    enabled: Boolean = true,
    trailing: @Composable () -> Unit,
) {
    Row(
        modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 11.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            BasicText(label, style = Ash.action.copy(color = if (enabled) Ash.Paper else Ash.Faint))
            if (note != null) BasicText(note, style = Ash.footnote, maxLines = 3)
        }
        Spacer(Modifier.width(12.dp))
        trailing()
    }
}

/** Anything at all, full width, with a group row's own padding. */
@Composable
fun GroupCustom(modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    Box(modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 13.dp)) { content() }
}

/** The hairline between two rows. */
@Composable
fun GroupSeparator(modifier: Modifier = Modifier) {
    Box(modifier.fillMaxWidth().padding(start = 16.dp).height(1.dp).background(Ash.Hairline))
}

/** Empty space inside a group. */
@Composable
fun GroupGap(height: Dp = 12.dp, modifier: Modifier = Modifier) {
    Spacer(modifier.height(height))
}

/** The small caps label above a group: "JOURNEY", "WORLD". */
@Composable
fun SectionHeader(text: String, modifier: Modifier = Modifier, action: (@Composable () -> Unit)? = null) {
    Row(
        modifier.fillMaxWidth().padding(start = 4.dp, end = 4.dp, top = 22.dp, bottom = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        BasicText(text, style = Ash.section, modifier = Modifier.weight(1f))
        if (action != null) action()
    }
}

/** A line of explanatory text under a header, indented to line up with the group. */
@Composable
fun SectionNote(text: String, modifier: Modifier = Modifier) {
    BasicText(
        text,
        style = Ash.footnote,
        modifier = modifier.fillMaxWidth().padding(start = 4.dp, end = 8.dp, bottom = 8.dp),
    )
}

// ---------------------------------------------------------------------------------------------
// Controls
// ---------------------------------------------------------------------------------------------

/**
 * A switch. The track fills with the accent and the knob goes dark when on, which is the only colour
 * change: the size and the shadow stay put so rows don't jump.
 */
@Composable
fun Toggle(on: Boolean, onToggle: () -> Unit, modifier: Modifier = Modifier, enabled: Boolean = true) {
    val w = 51.dp
    val h = 31.dp
    val pad = 2.dp
    val knob by animateFloatAsState(if (on) 1f else 0f, spring(stiffness = Spring.StiffnessMediumLow), label = "toggle")
    val track by animateColorAsState(if (on) Ash.Accent else Ash.PanelHigher, tween(180), label = "toggle-track")
    Pressable(onClick = onToggle, modifier = modifier.size(w, h), enabled = enabled, scaleTo = 0.95f, haptic = false) {
        Box(
            Modifier.size(w, h).clip(Ash.pill).background(track)
                .border(1.dp, if (on) Color.Transparent else Ash.Hairline, Ash.pill),
        ) {
            Box(
                Modifier
                    .padding(start = pad, end = pad)
                    .size(h - pad * 2)
                    .graphicsLayer { translationX = knob * (w - h).toPx() }
                    .clip(CircleShape)
                    .background(if (on) Ash.onAccent else Ash.Paper)
                    .shadow(2.dp, CircleShape),
            )
        }
    }
}

/**
 * A segmented control: the choices as one continuous track with the selected one raised. Used for
 * anything with two to four short options (resolution, shadows, weather).
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun <T> Segmented(options: List<Pair<T, String>>, value: T?, modifier: Modifier = Modifier,
                  enabled: Boolean = true, onPick: (T) -> Unit) {
    Row(
        modifier
            .clip(Ash.chipShape)
            .background(Ash.PanelHigher)
            .border(1.dp, Ash.Hairline, Ash.chipShape)
            .padding(2.dp),
        horizontalArrangement = Arrangement.spacedBy(2.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        for ((v, label) in options) {
            val on = v == value
            val bg by animateColorAsState(if (on) Ash.Accent else Color.Transparent, tween(160), label = "seg-bg")
            Pressable(onClick = { onPick(v) }, enabled = enabled && !on, scaleTo = 0.96f, haptic = false) {
                BasicText(
                    label,
                    style = if (on) Ash.button.copy(color = Ash.onAccent, fontWeight = FontWeight.SemiBold)
                    else Ash.button.copy(color = if (enabled) Ash.Muted else Ash.Faint),
                    maxLines = 1,
                    modifier = Modifier
                        .clip(Ash.chipShape)
                        .background(bg, Ash.chipShape)
                        .padding(horizontal = 13.dp, vertical = 7.dp),
                )
            }
        }
    }
}

/** A row of pills that wraps, for options with longer labels (presets, grass distance). */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun <T> PillRow(options: List<Pair<T, String>>, value: T?, modifier: Modifier = Modifier,
                enabled: Boolean = true, onPick: (T) -> Unit) {
    FlowRow(
        modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.spacedBy(7.dp),
        verticalArrangement = Arrangement.spacedBy(7.dp),
    ) {
        for ((v, label) in options) Pill(label, on = v == value, onClick = { onPick(v) }, enabled = enabled)
    }
}

// ---------------------------------------------------------------------------------------------
// Misc
// ---------------------------------------------------------------------------------------------

/** A thin indeterminate ring. */
@Composable
fun Spinner(size: Dp = 18.dp, color: Color = Ash.Accent, modifier: Modifier = Modifier) {
    val transition = rememberInfiniteTransition(label = "spinner")
    val angle by transition.animateFloat(
        0f, 360f,
        infiniteRepeatable(tween(850, easing = LinearEasing)),
        label = "spinner-angle",
    )
    Canvas(modifier.size(size)) {
        val stroke = 2.dp.toPx()
        val inset = stroke / 2
        val arcSize = Size(this.size.width - stroke, this.size.height - stroke)
        val at = Offset(inset, inset)
        drawArc(color.copy(alpha = 0.18f), 0f, 360f, false, topLeft = at, size = arcSize,
            style = Stroke(stroke, cap = StrokeCap.Round))
        drawArc(color, angle, 90f, false, topLeft = at, size = arcSize,
            style = Stroke(stroke, cap = StrokeCap.Round))
    }
}

/** A dot that breathes. The ember on the title card. */
@Composable
fun EmberDot(modifier: Modifier = Modifier, size: Dp = 6.dp) {
    val transition = rememberInfiniteTransition(label = "ember")
    val glow by transition.animateFloat(
        0.4f, 1f,
        infiniteRepeatable(tween(1500, easing = FastOutSlowInEasing), RepeatMode.Reverse),
        label = "ember-glow",
    )
    Box(modifier.size(size).scale(0.85f + glow * 0.15f).background(Ash.Ember, CircleShape))
}

/** Dims a row that isn't currently available. */
internal fun Modifier.disabled(enabled: Boolean): Modifier = if (enabled) this else this.alpha(0.45f)

/**
 * A click with no ripple and no press animation, for the scrim behind a sheet and for the sheet
 * itself (which must swallow the tap so the scrim's close doesn't fire).
 */
internal fun Modifier.clickableNoRipple(onClick: () -> Unit): Modifier =
    this.clickable(
        interactionSource = MutableInteractionSource(),
        indication = null,
        onClick = onClick,
    )

/**
 * Ghost text over a text field: the typed text again in invisible ink (so it wraps and takes
 * height exactly like the real thing) with the offered continuation in grey after it. Only the
 * grey itself is tappable to accept - every other tap falls through to the field, so cursor
 * placement and the IME keep working as if the ghost were not there.
 */
@Composable
internal fun BoxScope.GhostOverlay(input: String, ghost: String, style: TextStyle, maxLines: Int, onAccept: () -> Unit) {
    if (input.isEmpty() || ghost.isEmpty()) return
    var wpx by remember { mutableStateOf(0) }          // overlay width, to keep taps inside the field
    var hit by remember(ghost, input) { mutableStateOf<Rect?>(null) }   // where the grey sits
    BasicText(
        buildAnnotatedString {
            withStyle(SpanStyle(color = Color.Transparent)) { append(input) }
            withStyle(SpanStyle(color = Ash.Faint)) { append(ghost) }
        },
        style = style, maxLines = maxLines, softWrap = maxLines > 1, overflow = TextOverflow.Clip,
        onTextLayout = { res ->
            val line = res.getLineForOffset(input.length)
            hit = res.getBoundingBox(input.length).let { Rect(it.left, it.top, res.getLineRight(line), it.bottom) }
        },
        modifier = Modifier.matchParentSize().onSizeChanged { wpx = it.width },
    )
    val r = hit?.takeIf { it.right <= wpx } ?: return   // grey pushed out of view: nothing to tap
    val density = LocalDensity.current
    Box(
        Modifier
            .offset { IntOffset(r.left.roundToInt(), r.top.roundToInt()) }
            .size(with(density) { r.width.toDp() }, with(density) { r.height.toDp() })
            .clickableNoRipple(onAccept),
    )
}

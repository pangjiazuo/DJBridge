package org.djbridge.mobile

import android.widget.NumberPicker
import androidx.compose.animation.animateColorAsState
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.*
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.draw.*
import androidx.compose.ui.graphics.*
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.*
import androidx.compose.ui.text.style.*
import androidx.compose.ui.unit.*
import androidx.compose.ui.viewinterop.AndroidView

val blue
    @Composable get() = MaterialTheme.colorScheme.primary
val ink
    @Composable get() = MaterialTheme.colorScheme.onSurface
val secondary
    @Composable get() = MaterialTheme.colorScheme.onSurfaceVariant
val paper
    @Composable get() = MaterialTheme.colorScheme.surface
val red = Color(0xFFFF3B30)
val green = Color(0xFF34C759)
val orange = Color(0xFFFF9500)
val gold = Color(0xFFFFCC00)
val faint
    @Composable get() = secondary.copy(.13f)

@Composable
fun Theme(content: @Composable () -> Unit) {
    val colors =
        if (isSystemInDarkTheme())
            darkColorScheme(
                primary = Color(0xFF409CFF),
                background = Color.Black,
                surface = Color(0xFF1C1C1E),
                onSurface = Color.White,
                onSurfaceVariant = Color(0xFFA2A2AB),
            )
        else
            lightColorScheme(
                primary = Color(0xFF007AFF),
                background = Color(0xFFF2F2F7),
                surface = Color.White,
                onSurface = Color(0xFF101013),
                onSurfaceVariant = Color(0xFF73737C),
            )
    MaterialTheme(colorScheme = colors) {
        CompositionLocalProvider(LocalContentColor provides ink) {
            Box(
                Modifier.fillMaxSize().background(colors.background).safeDrawingPadding(),
                contentAlignment = Alignment.TopCenter,
            ) {
                Box(Modifier.widthIn(max = 680.dp).fillMaxSize()) { content() }
            }
        }
    }
}

@Composable
fun Group(heading: String = "", footer: String = "", content: @Composable ColumnScope.() -> Unit) {
    Column(Modifier.fillMaxWidth()) {
        if (heading.isNotEmpty())
            Text(
                heading,
                Modifier.padding(start = 16.dp, bottom = 7.dp),
                secondary,
                fontSize = 14.sp,
                fontWeight = FontWeight.Medium,
            )
        Column(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(paper),
            content = content,
        )
        if (footer.isNotEmpty()) Foot(footer)
    }
}

@Composable
fun Foot(text: String) {
    Text(
        text,
        Modifier.padding(start = 16.dp, end = 10.dp, top = 7.dp),
        secondary,
        fontSize = 13.sp,
        lineHeight = 18.sp,
    )
}

@Composable fun DividerLine() = HorizontalDivider(Modifier.padding(start = 16.dp), .6.dp, faint)

@Composable
fun Cell(
    enabled: Boolean = true,
    click: (() -> Unit)? = null,
    content: @Composable RowScope.() -> Unit,
) {
    Row(
        Modifier.fillMaxWidth()
            .heightIn(min = 50.dp)
            .then(
                if (click == null) Modifier
                else Modifier.clickable(enabled = enabled, onClick = click)
            )
            .padding(horizontal = 16.dp, vertical = 9.dp)
            .alpha(if (enabled) 1f else .42f),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        content = content,
    )
}

@Composable
fun Label(title: String, value: String = "", enabled: Boolean = true, click: (() -> Unit)? = null) {
    Cell(enabled, click) {
        Text(title, Modifier.weight(1f), ink, fontSize = 16.sp)
        if (value.isNotEmpty())
            Text(
                value,
                Modifier.widthIn(max = 196.dp),
                secondary,
                fontSize = 15.sp,
                textAlign = TextAlign.End,
            )
        if (click != null) Text("›", color = secondary.copy(.6f), fontSize = 24.sp)
    }
}

@Composable
fun Action(
    text: String,
    enabled: Boolean = true,
    destructive: Boolean = false,
    busy: Boolean = false,
    click: () -> Unit,
) {
    Cell(enabled, click) {
        Text(text, Modifier.weight(1f), if (destructive) red else blue, fontSize = 16.sp)
        if (busy) Spinner()
    }
}

@Composable
fun Spinner() =
    CircularProgressIndicator(Modifier.size(19.dp), color = secondary, strokeWidth = 2.dp)

@Composable
fun Loading(text: String) {
    Cell {
        Text(text, Modifier.weight(1f), secondary, fontSize = 16.sp)
        Spinner()
    }
}

@Composable
fun SmallSwitch(on: Boolean, enabled: Boolean = true, toggle: (Boolean) -> Unit) {
    val color by animateColorAsState(if (on) green else secondary.copy(.23f), label = "开关")
    Box(
        Modifier.size(51.dp, 31.dp)
            .clip(CircleShape)
            .background(color)
            .semantics { stateDescription = if (on) "已启用" else "已停用" }
            .clickable(enabled = enabled, role = Role.Switch) { toggle(!on) }
            .padding(2.dp),
        contentAlignment = if (on) Alignment.CenterEnd else Alignment.CenterStart,
    ) {
        Box(Modifier.size(27.dp).shadow(2.dp, CircleShape).background(Color.White, CircleShape))
    }
}

@Composable
fun Toggle(label: String, on: Boolean, enabled: Boolean = true, change: (Boolean) -> Unit) {
    Cell(enabled, { change(!on) }) {
        Text(label, Modifier.weight(1f), ink, fontSize = 16.sp)
        SmallSwitch(on, enabled, change)
    }
}

@Composable
fun Entry(
    value: String,
    hint: String,
    secret: Boolean = false,
    number: Boolean = false,
    enabled: Boolean = true,
    change: (String) -> Unit,
) {
    BasicTextField(
        value,
        change,
        Modifier.fillMaxWidth()
            .heightIn(min = 50.dp)
            .padding(horizontal = 16.dp, vertical = 12.dp)
            .semantics { contentDescription = hint },
        enabled = enabled,
        textStyle = TextStyle(color = ink, fontSize = 16.sp),
        singleLine = true,
        cursorBrush = SolidColor(blue),
        visualTransformation =
            if (secret) PasswordVisualTransformation() else VisualTransformation.None,
        keyboardOptions =
            KeyboardOptions(
                autoCorrectEnabled = false,
                keyboardType =
                    when {
                        secret -> KeyboardType.Password
                        number -> KeyboardType.Number
                        else -> KeyboardType.Text
                    },
            ),
        decorationBox = { field ->
            Box(contentAlignment = Alignment.CenterStart) {
                if (value.isEmpty()) Text(hint, color = secondary.copy(.7f), fontSize = 16.sp)
                field()
            }
        },
    )
}

@Composable
fun Tool(label: String, enabled: Boolean = true, action: () -> Unit) {
    Text(
        label,
        Modifier.heightIn(min = 42.dp)
            .clickable(enabled = enabled, onClick = action)
            .padding(horizontal = 12.dp, vertical = 10.dp),
        color = if (enabled) blue else secondary.copy(.45f),
        fontSize = 16.sp,
        fontWeight = FontWeight.Medium,
    )
}

@Composable
fun Confirm(
    title: String,
    body: String = "",
    ok: String = "确认",
    danger: Boolean = false,
    cancel: String = "取消",
    dismiss: () -> Unit,
    accept: () -> Unit,
) {
    AlertDialog(
        onDismissRequest = dismiss,
        title = { Text(title, fontSize = 19.sp, fontWeight = FontWeight.SemiBold) },
        text = if (body.isEmpty()) null else ({ Text(body, fontSize = 15.sp) }),
        confirmButton = {
            TextButton(onClick = accept) { Text(ok, color = if (danger) red else blue) }
        },
        dismissButton =
            if (cancel.isEmpty()) null else ({ TextButton(onClick = dismiss) { Text(cancel) } }),
    )
}

@Composable
fun Wheel(choices: List<Int>, current: Int, format: (Int) -> String, change: (Int) -> Unit) {
    key(choices.first(), choices.last(), choices.size) {
        AndroidView(
            modifier = Modifier.fillMaxWidth().height(160.dp),
            factory = { context ->
                NumberPicker(context).apply {
                    minValue = 0
                    maxValue = choices.lastIndex
                    wrapSelectorWheel = false
                    descendantFocusability = NumberPicker.FOCUS_BLOCK_DESCENDANTS
                    if (choices.size <= 150) displayedValues = choices.map(format).toTypedArray()
                    else setFormatter { format(choices[it]) }
                    value = choices.indexOf(current).coerceAtLeast(0)
                    setOnValueChangedListener { _, _, n -> change(choices[n]) }
                }
            },
            update = {
                it.textColor =
                    if ((it.resources.configuration.uiMode and 48) == 32)
                        android.graphics.Color.WHITE
                    else android.graphics.Color.BLACK
            },
        )
    }
}

@Composable
fun Pick(
    label: String,
    options: List<Int>,
    current: Int,
    format: (Int) -> String,
    enabled: Boolean = true,
    select: (Int) -> Unit,
) {
    var open by remember { mutableStateOf(false) }
    Label(label, if (current in options) format(current) else "不可用", enabled) { open = true }
    if (open) {
        var value by remember { mutableIntStateOf(current) }
        AlertDialog(
            onDismissRequest = { open = false },
            title = { Text(label, fontSize = 18.sp) },
            text = {
                if (options.size > 18) Wheel(options, current, format) { value = it }
                else
                    Column(Modifier.verticalScroll(rememberScrollState())) {
                        options.forEach { v ->
                            Cell(
                                click = {
                                    open = false
                                    select(v)
                                }
                            ) {
                                Text(
                                    format(v),
                                    Modifier.weight(1f),
                                    if (v == current) blue else ink,
                                    fontSize = 16.sp,
                                )
                                if (v == current) Text("✓", color = blue)
                            }
                        }
                    }
            },
            confirmButton = {
                if (options.size > 18)
                    TextButton(
                        onClick = {
                            open = false
                            select(value)
                        }
                    ) {
                        Text("确定")
                    }
            },
            dismissButton = { TextButton(onClick = { open = false }) { Text("取消") } },
        )
    }
}

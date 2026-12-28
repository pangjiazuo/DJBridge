package org.djbridge.mobile

import android.content.Intent
import android.provider.Settings as AndroidSettings
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.draw.*
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.*
import kotlin.math.*

@Composable
fun Home(activity: MainActivity, b: Bridge, s: Session?, go: (Page) -> Unit) {
    if (s?.connected == true) {
        PowerStatus(b, s, go)
        return
    }
    if (s == null || !s.boardConnected) {
        var candidate by remember { mutableStateOf<Nearby?>(null) }
        candidate?.let { item ->
            Confirm(
                "绑定 ${item.name}？",
                "请核对小板名称，把手机靠近小板。绑定后只有这部手机可以连接。",
                "绑定",
                dismiss = { candidate = null },
            ) {
                candidate = null
                b.connect(item, enroll = true)
            }
        }
        Group("DJBridge", b.notice) {
            if (s != null) Loading(if (b.joining) "正在绑定 ${s.name}…" else "${s.name}　正在连接…")
            else {
                b.nearby.values
                    .sortedByDescending { it.dbm }
                    .forEach { item ->
                        val canBind = b.paired == null && item.name.matches(boardPattern)
                        Cell(item.matched || canBind, {
                            if (item.matched) b.connect(item) else if (canBind) candidate = item
                        }) {
                            Column(Modifier.weight(1f)) {
                                Text(item.name, fontSize = 16.sp)
                                if (item.dbm in -127..-1)
                                    Text("${item.dbm} dBm", color = secondary, fontSize = 13.sp)
                            }
                            Text(
                                if (item.matched) "连接" else if (canBind) "绑定" else "未绑定",
                                color = if (item.matched || canBind) blue else secondary,
                            )
                        }
                        DividerLine()
                    }
                if (b.scanning) Action("停止搜索", busy = true) { b.endScan() }
                else Action(if (b.nearby.isEmpty()) "搜索 DJBridge" else "重新搜索") { activity.search() }
                val settings =
                    when {
                        "打开蓝牙" in b.notice -> AndroidSettings.ACTION_BLUETOOTH_SETTINGS
                        "定位服务" in b.notice -> AndroidSettings.ACTION_LOCATION_SOURCE_SETTINGS
                        "允许" in b.notice -> AndroidSettings.ACTION_APPLICATION_DETAILS_SETTINGS
                        else -> null
                    }
                if (settings != null) {
                    DividerLine()
                    Action("前往系统设置") {
                        val intent = Intent(settings)
                        if (settings == AndroidSettings.ACTION_APPLICATION_DETAILS_SETTINGS)
                            intent.data = android.net.Uri.parse("package:${activity.packageName}")
                        activity.startActivity(intent)
                    }
                }
            }
        }
        if (s == null && b.paired == null) {
            Foot("小板通电后 2 分钟内，在这里点「绑定」。请使用 1.1 或更新的固件。")
        }
        return
    }
    Group("DJBridge") { Label(s.name, "已连接") }
    if (s.phase == Phase.KEY || s.phase == Phase.AUTH) Authorization(s, go)
    else
        Group("电源", s.notice) {
            when (s.phase) {
                Phase.LINKING -> Loading("正在连接…")
                Phase.SCANNING -> Loading("正在搜索…")
                else -> {
                    s.stations.forEach { (address, type) ->
                        Cell(type != "91", { s.link(address) }) {
                            Column {
                                Text("DJI ${models[type]}", fontSize = 16.sp, color = blue)
                                if (type == "91")
                                    Text("暂不支持此型号的传输方式", fontSize = 13.sp, color = secondary)
                                Text(address, fontSize = 13.sp, color = secondary)
                            }
                        }
                        DividerLine()
                    }
                    Action("重新搜索") { s.scan() }
                }
            }
        }
}

@Composable
private fun Authorization(s: Session, go: (Page) -> Unit) {
    var entering by remember(s.station) { mutableStateOf(false) }
    var manual by remember { mutableStateOf(false) }
    var key by remember { mutableStateOf("") }
    Group(
        "电源授权",
        when {
            s.phase != Phase.KEY -> ""
            !s.supportsStore -> "当前固件仅支持保存到本机。升级后可转存到 DJBridge。"
            s.damaged -> "DJBridge 读取失败，请重新授权。"
            !s.saved || entering -> "验证通过后，授权将保存到 DJBridge。"
            else -> ""
        },
    ) {
        Label(models[s.model].orEmpty(), s.station)
        DividerLine()
        when {
            s.phase == Phase.AUTH || s.task == Task.FORGET ->
                Loading(if (s.phase == Phase.AUTH) "正在验证…" else "正在删除…")
            !entering && (s.saved || s.known) -> {
                if (s.saved) Action("使用 DJBridge 授权") { s.useSaved() }
                else Action(if (s.supportsStore) "验证并保存到 DJBridge" else "使用本机授权") { s.authorize() }
                DividerLine()
                Action("重新授权") { entering = true }
            }
            else -> {
                Action("登录 DJI 账号") { go(Page.ACCOUNT) }
                DividerLine()
                Label("手动输入") { manual = !manual }
                if (manual) {
                    DividerLine()
                    Entry(key, "32 位设备凭据", secret = true) { key = it }
                    DividerLine()
                    Action("验证并保存", key.matches(credential)) {
                        s.authorize(key)
                        key = ""
                    }
                }
            }
        }
    }
}

@Composable
private fun PowerStatus(b: Bridge, s: Session, go: (Page) -> Unit) {
    val t = s.telemetry
    val bat = t.battery
    val pct = t.soc?.roundToInt()
    val can = s.editable && !b.preview
    var selected by remember(s) { mutableStateOf<Port?>(null) }
    LaunchedEffect(s.phase, s.ports) {
        if (s.phase != Phase.ONLINE || selected !in s.ports) selected = null
    }
    val tint =
        when {
            pct == null -> secondary
            pct <= 20 -> red
            pct <= 50 -> gold
            else -> green
        }
    Group {
        Column(
            Modifier.padding(horizontal = 17.dp, vertical = 16.dp),
            verticalArrangement = Arrangement.spacedBy(13.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    if (pct == null) "—" else "$pct%",
                    Modifier.semantics { contentDescription = "电量" },
                    ink,
                    fontSize = 35.sp,
                    fontWeight = FontWeight.SemiBold,
                )
                val mins = bat["minutes"] ?: 0
                if (
                    b.settings["estimate"] == true &&
                        mins in 1..65534 &&
                        (bat["direction"] ?: -1) in 0..2
                ) {
                    val duration =
                        if (mins < 60) "$mins 分钟"
                        else "${mins/60}小时" + if (mins % 60 == 0) "" else "${mins%60}分"
                    Text(
                        (if (bat["direction"] == 1) "充满还需 " else "剩余 ") + duration,
                        Modifier.weight(1f).padding(horizontal = 8.dp),
                        secondary,
                        fontSize = 14.sp,
                        textAlign = androidx.compose.ui.text.style.TextAlign.End,
                    )
                } else Spacer(Modifier.weight(1f))
                t.lamp?.let { LampButton(s, it, can) }
            }
            Box(Modifier.fillMaxWidth().height(9.dp).clip(CircleShape).background(faint)) {
                Box(
                    Modifier.fillMaxHeight()
                        .fillMaxWidth((t.soc ?: 0.0).toFloat() / 100f)
                        .background(tint, CircleShape)
                )
            }
            val values =
                listOf(
                    t.watts?.let { "${it.input} W" },
                    t.watts?.let { "${it.output} W" },
                    t.temperature,
                )
            val labels = listOf("输入", "输出", "温度")
            val colors =
                listOf(
                    green,
                    blue,
                    when (bat["thermal"]) {
                        2 -> red
                        3 -> Color(0xFF32ADE6)
                        else -> orange
                    },
                )
            BoxWithConstraints(Modifier.fillMaxWidth()) {
                if (maxWidth.value / LocalDensity.current.fontScale < 269) {
                    Column { labels.forEachIndexed { i, label -> Label(label, values[i] ?: "—") } }
                } else
                    Row {
                        labels.forEachIndexed { i, label ->
                            Column(
                                Modifier.weight(1f),
                                verticalArrangement = Arrangement.spacedBy(4.dp),
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(5.dp),
                                ) {
                                    if (i < 2)
                                        Text(
                                            if (i == 0) "↙" else "↗",
                                            color = colors[i],
                                            fontSize = 18.sp,
                                            fontWeight = FontWeight.Bold,
                                        )
                                    else Thermometer(colors[2])
                                    Text(label, color = secondary, fontSize = 14.sp)
                                }
                                Text(
                                    values[i] ?: "—",
                                    fontSize = 17.sp,
                                    fontWeight = FontWeight.SemiBold,
                                )
                            }
                        }
                    }
            }
        }
    }
    Column {
        if (s.ports.isEmpty())
            Group {
                if (s.phase == Phase.LOADING) Loading("正在读取…")
                else Cell { Text(s.notice.ifEmpty { "无可用端口" }, color = secondary) }
            }
        else
            BoxWithConstraints(Modifier.fillMaxWidth()) {
                val min =
                    when {
                        LocalDensity.current.fontScale > 1.4f -> 206
                        LocalDensity.current.fontScale > 1.05f -> 140
                        else -> 101
                    }
                val columns = ((maxWidth.value + 8) / (min + 8)).toInt().coerceAtLeast(1)
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    for (row in s.ports.chunked(columns)) {
                        Row(
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            modifier = Modifier.height(IntrinsicSize.Min),
                        ) {
                            for (p in row) {
                                val on = p.enabled == true
                                val meter =
                                    t.meters[p.title]?.takeIf { b.settings["meters"] == true }
                                val status =
                                    when {
                                        s.pending == p -> "确认中"
                                        meter != null && meter.input > 0 -> "↓ ${meter.input} W"
                                        meter != null && meter.output > 0 -> "${meter.output} W"
                                        p.enabled == null -> "未知"
                                        on -> "开"
                                        else -> "关"
                                    }
                                Column(
                                    Modifier.weight(1f)
                                        .fillMaxHeight()
                                        .clip(RoundedCornerShape(18.dp))
                                        .background(if (on) blue else paper)
                                        .clickable(enabled = p.offered && can) { selected = p }
                                        .padding(horizontal = 12.dp, vertical = 11.dp),
                                    verticalArrangement = Arrangement.spacedBy(7.dp),
                                ) {
                                    Row(verticalAlignment = Alignment.CenterVertically) {
                                        if (s.pending == p) Spinner() else PowerIcon(on, p.offered)
                                        Spacer(Modifier.weight(1f))
                                        Text(
                                            status,
                                            color = if (on) Color.White else secondary,
                                            fontSize = 12.sp,
                                            fontWeight = FontWeight.Medium,
                                        )
                                    }
                                    Text(
                                        p.title,
                                        color = if (on) Color.White else ink,
                                        fontSize = 15.sp,
                                        fontWeight = FontWeight.SemiBold,
                                    )
                                }
                            }
                            repeat(columns - row.size) { Spacer(Modifier.weight(1f)) }
                        }
                    }
                }
            }
        val status =
            when {
                s.task == Task.AUTO -> "自动化执行中…"
                s.phase == Phase.SETTING -> "正在确认状态…"
                else -> s.result
            }
        if (status.isNotEmpty()) Foot(status)
    }
    if (s.feature >= 4) Group { Label("电源设置") { go(Page.POWER) } }
    selected?.let { port ->
        val action = if (port.enabled == true) "关闭" else "开启"
        Confirm(
            "$action ${port.title}？",
            ok = action,
            danger = port.enabled == true,
            dismiss = { selected = null },
        ) {
            selected = null
            s.toggle(port)
        }
    }
}

@Composable
private fun Thermometer(color: Color) {
    Canvas(Modifier.size(13.dp, 18.dp)) {
        drawLine(
            color,
            Offset(center.x, 3.dp.toPx()),
            Offset(center.x, 13.dp.toPx()),
            3.dp.toPx(),
            StrokeCap.Round,
        )
        drawCircle(color, 3.5.dp.toPx(), Offset(center.x, 13.dp.toPx()))
        for (i in 0..2) drawLine(
            color,
            Offset(center.x + 3.dp.toPx(), (3 + i * 3).dp.toPx()),
            Offset(center.x + 5.dp.toPx(), (3 + i * 3).dp.toPx()),
            1.dp.toPx(),
        )
    }
}

@Composable
private fun LampButton(s: Session, lamp: Lamp, enabled: Boolean) {
    var menu by remember { mutableStateOf(false) }
    val color = if (lamp.on) orange else secondary
    Box {
        Canvas(
            Modifier.size(44.dp)
                .clip(CircleShape)
                .background(color.copy(.13f))
                .semantics { contentDescription = "照明灯，长按调节亮度" }
                .combinedClickable(enabled = enabled, onLongClick = { menu = true }) {
                    s.apply(lamp.mode, if (lamp.on) 1 else 2)
                }
        ) {
            val r = 7.dp.toPx()
            val c = Offset(center.x, center.y - 3.dp.toPx())
            drawCircle(
                color,
                r,
                c,
                style =
                    if (lamp.on) androidx.compose.ui.graphics.drawscope.Fill
                    else Stroke(1.8.dp.toPx()),
            )
            for (i in 0..1) drawLine(
                color,
                Offset(center.x - 3.dp.toPx(), center.y + (6 + i * 3).dp.toPx()),
                Offset(center.x + 3.dp.toPx(), center.y + (6 + i * 3).dp.toPx()),
                2.dp.toPx(),
                StrokeCap.Round,
            )
        }
        DropdownMenu(expanded = menu, onDismissRequest = { menu = false }) {
            lamp.levels.forEach { value ->
                val text =
                    when (value) {
                        lamp.levels.first() -> "低"
                        lamp.levels.last() -> "高"
                        else -> "中"
                    }
                DropdownMenuItem(
                    text = {
                        Text(
                            text +
                                if (lamp.mode.value == 2 && lamp.brightness.value == value) " ✓"
                                else ""
                        )
                    },
                    onClick = {
                        menu = false
                        s.apply(lamp.brightness, value)
                    },
                )
            }
        }
    }
}

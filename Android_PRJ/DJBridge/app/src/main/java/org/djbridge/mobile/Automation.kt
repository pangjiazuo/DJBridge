package org.djbridge.mobile

import android.app.TimePickerDialog
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.*

@Composable
fun Automations(b: Bridge, s: Session?, home: () -> Unit, edit: (Int) -> Unit) {
    if (s?.connected != true) {
        Group { Action("前往首页连接电源", click = home) }
        val cached = remember(s) { b.cached() }
        if (cached.isNotEmpty())
            Group("上次连接") {
                cached.forEachIndexed { i, r ->
                    if (i > 0) DividerLine()
                    Label(r.summary, r.action)
                }
            }
        return
    }
    var removing by remember { mutableStateOf<Int?>(null) }
    val can = s.editable && s.feature >= 5
    Group(footer = s.ruleStatus) {
        if (s.rules.isEmpty()) {
            if (s.phase == Phase.LOADING || s.task == Task.READ_PLAN) Loading("正在读取…")
            else Cell { Text(if (s.targets.isEmpty()) "暂无可用动作" else "暂无自动化", color = secondary) }
        }
        s.rules.forEachIndexed { i, r ->
            if (i > 0) DividerLine()
            Row(
                Modifier.fillMaxWidth()
                    .pointerInput(r, can) {
                        if (can) {
                            var dx = 0f
                            detectHorizontalDragGestures(
                                onDragStart = { dx = 0f },
                                onDragEnd = { if (dx < -64.dp.toPx()) removing = i },
                            ) { change, d ->
                                change.consume()
                                dx += d
                            }
                        }
                    }
                    .padding(end = 16.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Column(
                    Modifier.weight(1f)
                        .clickable(enabled = can) { edit(i) }
                        .padding(horizontal = 16.dp, vertical = 11.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Text(r.summary, fontSize = 16.sp)
                    Text(r.action, fontSize = 14.sp, color = secondary)
                }
                SmallSwitch(r.enabled, can && !r.draft) { active ->
                    s.replace(s.rules.toMutableList().apply { set(i, r.copy(enabled = active)) })
                }
            }
        }
        if (s.needsSync) {
            DividerLine()
            Action("同步到 DJBridge", can) { s.replace(s.rules) }
        }
    }
    if (s.feature < 5) Foot("请更新 DJBridge 固件")
    else if (s.engine.clockSource == 0 && s.rules.any { it.enabled && it.trigger == 0 }) {
        Group { Action("同步时间") { s.engine.sync() } }
    }
    removing?.let { index ->
        Confirm("删除自动化？", ok = "删除", danger = true, dismiss = { removing = null }) {
            removing = null
            if (index in s.rules.indices) s.replace(s.rules.filterIndexed { i, _ -> i != index })
        }
    }
}

@Composable
fun Editor(s: Session, index: Int, close: () -> Unit) {
    val context = LocalContext.current
    val targets = s.targets
    var rule by remember {
        mutableStateOf(
            s.rules.getOrNull(index)?.let { if (it.draft) it.copy(enabled = true) else it }
                ?: Rule(target = targets.firstOrNull() ?: Target(4, 1))
        )
    }
    var error by remember { mutableStateOf("") }
    var remove by remember { mutableStateOf(false) }
    var sub by remember { mutableStateOf("") }
    val selected = targets.indexOf(rule.target)
    val proposal =
        s.rules.toMutableList().apply { if (index in indices) set(index, rule) else add(rule) }
    val kind = if (rule.bluetooth) "B" else "W"
    val e = s.engine
    BackHandler(sub.isNotEmpty()) { sub = "" }
    Column(Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxWidth().padding(8.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.weight(1f)) {
                Tool(if (sub.isEmpty()) "取消" else "‹ 返回") {
                    if (sub.isEmpty()) close() else sub = ""
                }
            }
            Text(
                sub.ifEmpty { if (index < 0) "添加自动化" else "编辑自动化" },
                fontSize = 17.sp,
                fontWeight = FontWeight.SemiBold,
            )
            Box(Modifier.weight(1f), contentAlignment = Alignment.CenterEnd) {
                if (sub.isEmpty())
                    Tool("保存", s.editable && rule.valid && !rule.draft && selected >= 0) {
                        if (!Plan.valid(proposal)) error = "已有相同条件的动作。"
                        else if (s.replace(proposal)) close() else error = s.ruleStatus
                    }
                else if (sub != "重复") Tool("刷新", e.scanning.isEmpty()) { e.scan(kind) }
            }
        }
        key(sub) {
            Column(
                Modifier.verticalScroll(rememberScrollState()).padding(20.dp),
                verticalArrangement = Arrangement.spacedBy(25.dp),
            ) {
                if (sub == "重复")
                    Group {
                        for (d in 0..6) {
                            if (d > 0) DividerLine()
                            val mask = 1 shl d
                            Toggle("星期${weekdays[d]}", rule.days and mask != 0) {
                                rule = rule.copy(days = rule.days xor mask)
                            }
                        }
                    }
                else if (sub.isNotEmpty()) {
                    DisposableEffect(kind) {
                        e.scan(kind)
                        onDispose { e.clearScan() }
                    }
                    Group {
                        RadioRows(e, kind, false) {
                            rule = rule.copy(name = it)
                            sub = ""
                        }
                    }
                } else {
                    val foot =
                        when {
                            rule.trigger in 1..6 -> "越过阈值时执行一次。"
                            rule.named && rule.name.isNotEmpty() && !rule.valid -> "名称最长 32 字节。"
                            rule.named ->
                                listOfNotNull(
                                        if (!rule.bluetooth) "仅限 2.4 GHz，无需密码。" else null,
                                        if (rule.trigger >= 12) "发现后连续两次未检测到时执行。" else null,
                                    )
                                    .joinToString("\n")
                            else -> ""
                        }
                    Group("如果", foot) {
                        Pick("条件", s.triggers, rule.trigger, { conditions[it] }) { t ->
                            if (t != rule.trigger)
                                rule =
                                    rule.copy(
                                        trigger = t,
                                        days = 127,
                                        value =
                                            when (t) {
                                                0 -> 480
                                                1,
                                                2 -> 20
                                                in 3..6 -> 100
                                                else -> 0
                                            },
                                        name =
                                            if (t >= 10 && (t in 11..12) == rule.bluetooth)
                                                rule.name
                                            else "",
                                    )
                        }
                        if (rule.trigger < 7 || rule.named) DividerLine()
                        when (rule.trigger) {
                            0 -> {
                                Label("时间", rule.time) {
                                    TimePickerDialog(
                                            context,
                                            { _, h, m -> rule = rule.copy(value = h * 60 + m) },
                                            rule.value / 60,
                                            rule.value % 60,
                                            true,
                                        )
                                        .show()
                                }
                                DividerLine()
                                Label("重复", rule.daysLabel) { sub = "重复" }
                            }
                            1,
                            2 ->
                                Wheel((0..100).toList(), rule.value, { "$it%" }) {
                                    rule = rule.copy(value = it)
                                }
                            in 3..6 ->
                                Row(verticalAlignment = Alignment.CenterVertically) {
                                    Text("功率 (W)", Modifier.padding(start = 16.dp))
                                    Entry(
                                        if (rule.value < 0) "" else rule.value.toString(),
                                        "0–20000",
                                        number = true,
                                    ) {
                                        if (it.length <= 5 && it.all(Char::isDigit))
                                            rule = rule.copy(value = it.toIntOrNull() ?: -1)
                                    }
                                }
                            in 10..13 -> {
                                Entry(rule.name, if (rule.bluetooth) "蓝牙广播名称" else "Wi-Fi 名称") {
                                    rule = rule.copy(name = it)
                                }
                                if (s.feature >= 8) {
                                    DividerLine()
                                    Label("从附近选择") {
                                        sub = if (rule.bluetooth) "附近的蓝牙" else "附近的 Wi-Fi"
                                    }
                                }
                            }
                        }
                    }
                    Group("就执行") {
                        Pick(
                            "动作",
                            targets.indices.toList(),
                            selected,
                            { targets[it].title },
                            targets.isNotEmpty(),
                        ) {
                            rule = rule.copy(target = targets[it])
                        }
                        DividerLine()
                        Pick(
                            "状态",
                            listOf(0, 1),
                            if (rule.on) 1 else 0,
                            { if (it == 1) "开启" else "关闭" },
                        ) {
                            rule = rule.copy(on = it == 1)
                        }
                    }
                    Group { Toggle("启用", rule.enabled) { rule = rule.copy(enabled = it) } }
                    if (index >= 0) Group { Action("删除自动化", s.editable, true) { remove = true } }
                }
            }
        }
    }
    if (error.isNotEmpty())
        Confirm(error, ok = "好", cancel = "", dismiss = { error = "" }) { error = "" }
    if (remove)
        Confirm("删除自动化？", ok = "删除", danger = true, dismiss = { remove = false }) {
            remove = false
            if (s.replace(s.rules.filterIndexed { i, _ -> i != index })) close()
        }
}

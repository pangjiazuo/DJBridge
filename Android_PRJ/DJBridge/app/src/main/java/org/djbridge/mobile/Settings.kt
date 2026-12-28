package org.djbridge.mobile

import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.*
import androidx.compose.ui.unit.*

@Composable
fun Settings(b: Bridge, s: Session?, go: (Page) -> Unit) {
    val e = s?.engine
    val version = s?.feature ?: 0
    Group("连接") {
        Toggle("自动连接上次的设备", b.autoConnect) { b.setting("auto", it) }
        DividerLine()
        Toggle("回到前台时刷新", b.settings["refresh"] == true) { b.setting("refresh", it) }
        DividerLine()
        Label("手机绑定", b.paired ?: "未绑定") { go(Page.PAIR) }
        Accessory(b)
        if (!s?.firmware.isNullOrEmpty()) {
            DividerLine()
            Label("ESP32 固件", s!!.firmware)
        }
        DividerLine()
        Action(
            "导出 ESP32 日志",
            s != null && s.firmware.isNotEmpty() && !s.engine.exporting && !b.preview,
            busy = e?.exporting == true,
        ) {
            if (s != null) s.engine.export(s.firmware)
        }
    }
    Group("自动化", e?.historyStatus.orEmpty()) {
        Toggle("失败通知", b.alertFailures) { b.setting("alerts", it) }
        DividerLine()
        Label("失败记录", (e?.failures?.size ?: 0).toString(), version >= 5) { go(Page.HISTORY) }
    }
    Group(
        "ESP32 时间",
        when {
            version >= 5 -> ""
            s?.boardConnected == true -> "请更新 DJBridge 固件"
            else -> "请连接 DJBridge"
        },
    ) {
        Toggle("连接时同步时间", b.autoSync) { b.setting("sync", it) }
        DividerLine()
        Action("立即同步", version >= 5 && e?.clockStatus != "正在同步…" && !b.preview) { e?.sync() }
        if (version >= 6) {
            DividerLine()
            Label("Wi-Fi 校时") { go(Page.NETWORK) }
        }
        if (version >= 5 && e != null) {
            if (e.clockTime > 0) {
                DividerLine()
                Label(
                    listOf("时间", "上次同步", "电源校时", "板载时钟", "网络校时")[e.clockSource],
                    stamp(e.clockTime),
                )
            } else if (e.clockStatus.isEmpty()) {
                DividerLine()
                Cell { Text("定时任务等待校时", color = secondary) }
            }
            if (e.clockStatus.isNotEmpty()) {
                DividerLine()
                Cell { Text(e.clockStatus, color = secondary) }
            }
        }
    }
    Group("首页") {
        Toggle("显示剩余时间", b.settings["estimate"] == true) { b.setting("estimate", it) }
        DividerLine()
        Toggle("显示端口功率", b.settings["meters"] == true) { b.setting("meters", it) }
    }
}

@Composable
fun Pairing(activity: MainActivity, b: Bridge) {
    var confirm by remember { mutableStateOf(false) }
    Group("DJBridge", "请用 USB 数据线将 ESP32-C3 直接接到支持 OTG 的手机上。绑定成功后改用蓝牙连接。") {
        Label("当前绑定", b.paired ?: "未绑定")
        DividerLine()
        Action(
            if (activity.enrolling) "正在绑定…" else "通过 USB 绑定",
            !activity.enrolling && b.session == null,
            busy = activity.enrolling,
        ) {
            confirm = true
        }
    }
    if (b.session != null) Foot("请先在设备信息中断开蓝牙连接。")
    Group("换机") {
        Cell {
            Text(
                "每块 DJBridge 只能绑定一部手机。清除旧绑定会同时删除板上的电源授权、自动化和历史。请先记录需要保留的设置。",
                fontSize = 15.sp,
                lineHeight = 23.sp,
            )
        }
    }
    if (confirm)
        Confirm(
            "绑定连接的 DJBridge？",
            "将通过 USB 交换公钥。此操作不会清除板上已有的手机绑定。",
            "绑定",
            dismiss = { confirm = false },
        ) {
            confirm = false
            activity.bindBoard()
        }
}

@Composable
fun ClearLogs(b: Bridge) {
    var confirm by remember { mutableStateOf(false) }
    Tool("清除", b.logs.isNotEmpty()) { confirm = true }
    if (confirm)
        Confirm("清除所有日志？", ok = "清除日志", danger = true, dismiss = { confirm = false }) {
            confirm = false
            b.clearLogs()
        }
}

@Composable
fun Logs(activity: MainActivity, b: Bridge, modifier: Modifier) {
    val entries = b.logs.asReversed()
    LazyColumn(modifier.fillMaxWidth(), contentPadding = PaddingValues(20.dp)) {
        item {
            Group { Action("导出日志", entries.isNotEmpty()) { activity.share(b.logText()) } }
            Text(
                if (entries.isEmpty()) "暂无日志" else "最近记录",
                Modifier.padding(start = 16.dp, top = 26.dp, bottom = 8.dp),
                color = secondary,
                fontSize = 14.sp,
            )
        }
        itemsIndexed(entries) { i, line ->
            Column(
                Modifier.fillMaxWidth()
                    .background(
                        paper,
                        androidx.compose.foundation.shape.RoundedCornerShape(
                            topStart = if (i == 0) 20.dp else 0.dp,
                            topEnd = if (i == 0) 20.dp else 0.dp,
                            bottomStart = if (i == entries.lastIndex) 20.dp else 0.dp,
                            bottomEnd = if (i == entries.lastIndex) 20.dp else 0.dp,
                        ),
                    )
            ) {
                if (i > 0) DividerLine()
                Cell {
                    Column {
                        Text(line.substringAfter("] "), fontSize = 16.sp)
                        Text(
                            line.take(19) + "　" + line.substringAfter("[").substringBefore("]"),
                            color = secondary,
                            fontSize = 12.sp,
                        )
                    }
                }
            }
        }
    }
}

@Composable
fun ClearFaults(e: Engine) {
    var confirm by remember { mutableStateOf(false) }
    if (e.failures.isNotEmpty()) Tool("清空") { confirm = true }
    if (confirm)
        Confirm("清空 DJBridge 上的失败记录？", ok = "清空", danger = true, dismiss = { confirm = false }) {
            confirm = false
            e.requestHistory(true)
        }
}

@Composable
fun History(e: Engine?) {
    LaunchedEffect(e, e?.failures) { e?.acknowledge() }
    Group(footer = e?.historyStatus.orEmpty()) {
        if (e == null || e.failures.isEmpty())
            Cell { Text(if (e == null) "请连接 DJBridge" else "暂无失败记录", color = secondary) }
        e?.failures?.forEachIndexed { index, f ->
            if (index > 0) DividerLine()
            Cell {
                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    Text(f.description, fontSize = 16.sp)
                    Text(f.reason + " · 已重试 10 次", color = secondary, fontSize = 15.sp)
                    Text(
                        if (f.timestamp == 0L) "时间未同步"
                        else stamp(f.timestamp, "yyyy年MM月dd日 HH:mm:ss"),
                        color = secondary,
                        fontSize = 13.sp,
                    )
                }
            }
        }
    }
}

@Composable
fun RadioRows(e: Engine, kind: String, joining: Boolean, select: (String) -> Unit) {
    val title = if (kind == "B") "蓝牙" else "Wi-Fi"
    when {
        e.scanning.isNotEmpty() -> Loading("扫描中…")
        e.radioError -> Cell { Text("扫描失败，请重试。", color = secondary) }
        e.radios.isEmpty() -> Cell { Text("未发现附近的$title", color = secondary) }
        else ->
            e.radios.forEachIndexed { i, r ->
                if (i > 0) DividerLine()
                Cell(!joining || (r.join && !e.joining), { select(r.name) }) {
                    Text(r.name, Modifier.weight(1f), fontSize = 16.sp)
                    Text(
                        if (joining && !r.join) "不支持" else "${r.dbm} dBm",
                        color = secondary,
                        fontSize = 13.sp,
                    )
                }
            }
    }
}

@Composable
fun Network(s: Session, preview: Boolean) {
    val e = s.engine
    var selected by remember { mutableStateOf<String?>(null) }
    var clear by remember { mutableStateOf(false) }
    DisposableEffect(e) {
        if (!preview) e.scan("W")
        onDispose { e.clearScan() }
    }
    Group(footer = "扫描或校时结束后，DJBridge 自动关闭 Wi-Fi。") {
        Label("网络", if (e.networkSaved) "已保存" else "未配置")
        if (e.networkState.isNotEmpty()) {
            DividerLine()
            Cell { Text(e.networkState, color = secondary) }
        }
        if (e.networkSaved) {
            DividerLine()
            Action("立即校时", !e.joining && !preview) { e.network(false) }
        }
    }
    if (s.feature >= 8)
        Group("附近的 2.4 GHz Wi-Fi", "支持 WPA2 和 WPA3 个人网络。") {
            RadioRows(e, "W", true) { selected = it }
        }
    Group {
        Action("其他网络…", !e.joining && !preview) { selected = "" }
        if (e.networkSaved) {
            DividerLine()
            Action("忘记网络", !e.joining && !preview, true) { clear = true }
        }
    }
    if (clear)
        Confirm("忘记网络？", ok = "忘记", danger = true, dismiss = { clear = false }) {
            clear = false
            e.network(true)
        }
    selected?.let { original ->
        var name by remember { mutableStateOf(original) }
        var password by remember { mutableStateOf("") }
        AlertDialog(
            onDismissRequest = { selected = null },
            title = { Text("加入网络", fontSize = 19.sp) },
            text = {
                Group {
                    if (original.isEmpty()) Entry(name, "网络名称") { name = it }
                    else Label("网络", original)
                    DividerLine()
                    Entry(password, "密码", secret = true) { password = it }
                }
            },
            confirmButton = {
                Tool("连接", networkCommand(name, password) != null) {
                    e.join(name, password)
                    password = ""
                    selected = null
                }
            },
            dismissButton = { Tool("取消") { selected = null } },
        )
    }
}

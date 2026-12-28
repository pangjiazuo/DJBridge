package org.djbridge.mobile

import androidx.compose.material3.Text
import androidx.compose.runtime.*
import kotlin.math.abs

@Composable
private fun Values(heading: String, values: List<Pair<String, String>>) {
    if (values.isEmpty()) return
    Group(heading) {
        values.forEachIndexed { i, (key, value) ->
            if (i > 0) DividerLine()
            Label(key, value)
        }
    }
}

@Composable
fun Details(b: Bridge, s: Session) {
    var forget by remember { mutableStateOf(false) }
    val t = s.telemetry
    val battery = t.battery
    val info = t.info
    Values(
        "",
        buildList {
            add("DJBridge" to s.name)
            if (s.station.isNotEmpty()) {
                add("电源" to models[s.model].orEmpty())
                add("蓝牙地址" to s.station)
            }
            if (s.phase == Phase.KEY || s.connected) add("电源授权" to s.profile)
            if (t.lastReading > 0) add("更新时间" to stamp(t.lastReading, "HH:mm:ss"))
        },
    )
    Values(
        "电池",
        buildList {
            when (battery["primary"]) {
                1 -> add("主电池" to "充电中")
                2 -> add("主电池" to "放电中")
            }
            t.temperature?.let {
                add(
                    "温度" to
                        (it +
                            when (battery["thermal"]) {
                                2 -> " · 高温"
                                3 -> " · 低温"
                                else -> ""
                            })
                )
            }
            battery["runtime"]?.let { add("主电池运行时间" to "$it 分钟") }
            info["cycles"]?.let { add("循环次数" to it) }
            info["capacity"]?.takeIf { it != "0" }?.let { add("容量" to "$it Wh") }
            when (info["charge"]) {
                "1" -> add("充电类型" to "普通充电")
                "2" -> add("充电类型" to "维护充电")
            }
            t.packs.forEach { (id, text) -> add("扩展电池 $id" to text) }
        },
    )
    Values(
        "设备",
        buildList {
            info
                .filterKeys { it.startsWith("accessory") }
                .forEach { (_, v) ->
                    val k = v.firstOrNull()?.digitToIntOrNull() ?: 0
                    if (k in 1..5 && !v.endsWith("--")) add(attachments[k] to v.drop(2))
                }
            info["firmware"]?.let { add("固件版本" to it) }
            info["radio"]?.let { add("无线模块" to it) }
            info["cloud"]?.let { add("云连接" to if (it == "1") "已连接" else "未连接") }
            info["screen"]?.toIntOrNull()?.let { add("屏幕休眠" to duration(it)) }
            info["zone"]
                ?.toIntOrNull()
                ?.takeIf { it in -840..840 }
                ?.let {
                    add(
                        "时区" to
                            fmt(
                                "UTC%s%02d:%02d",
                                if (it < 0) "-" else "+",
                                abs(it) / 60,
                                abs(it) % 60,
                            )
                    )
                }
        },
    )
    Values("配件", t.accessories.toSortedMap().map { it.key to it.value.text })
    Values(
        "端口功率",
        t.meters.toSortedMap().map { (key, m) ->
            key to if (m.input > 0) "输入 ${m.input} W　输出 ${m.output} W" else "${m.output} W"
        },
    )
    Group {
        Action("断开连接", s.phase != Phase.SETTING && s.task == Task.NONE && !b.preview) {
            b.disconnect()
        }
        if ((s.known || s.saved || s.damaged) && (s.editable || s.phase == Phase.KEY)) {
            DividerLine()
            Action("删除电源授权", s.task == Task.NONE && !b.preview, true) { forget = true }
        }
    }
    if (forget)
        Confirm(
            if (s.saved || s.damaged) "从 DJBridge 和本机删除此电源授权？" else "从本机删除此电源授权？",
            "删除后将停止此电源的自动连接并移除相关任务。",
            "删除",
            true,
            dismiss = { forget = false },
        ) {
            forget = false
            s.forget()
        }
}

@Composable
fun PowerSettings(s: Session, can: Boolean) {
    var change by remember { mutableStateOf<Pair<Option, Int>?>(null) }
    val all = s.telemetry.options
    if (all.isEmpty())
        Group {
            if (s.task == Task.READ_OPTIONS) Loading("正在读取…")
            else Cell { Text("未读取到可用设置", color = secondary) }
        }
    val sections =
        listOf(listOf(1, 2, 7, 3, 4), listOf(5, 6, 8), listOf(9, 10, 11)).map { ids ->
            ids.mapNotNull { id -> all.firstOrNull { it.id == id } }
        } + all.filter { it.accessory }.groupBy { it.attachment }.values.toList()
    for (section in sections.filter { it.isNotEmpty() }) {
        val margin = s.telemetry.info["margin"]
        Group(
            section.first().attachment,
            if (section.any { it.id == 8 } && margin != null) "低电量提醒在放电下限以上 $margin% 触发。" else "",
        ) {
            section.forEachIndexed { i, o ->
                if (i > 0) DividerLine()
                key(o.id, o.value) {
                    if (o.toggle)
                        Toggle(o.title, o.value == 1, can && 1 in o.choices && 2 in o.choices) {
                            change = o to if (it) 1 else 2
                        }
                    else
                        Pick(o.title, o.choices, o.value, o::label, can) {
                            if (it != o.value) change = o to it
                        }
                }
            }
        }
    }
    if (s.settingStatus.isNotEmpty()) Foot(s.settingStatus)
    change?.let { (o, v) ->
        val body =
            when {
                o.accessory -> o.attachment
                o.id == 6 -> "调节亮度会开启常亮。"
                o.id in 1..2 && all.any { it.id == 4 } -> "备用电量将限制在新的充放电范围内。"
                else -> ""
            }
        Confirm("${o.title}改为${o.label(v)}？", body, dismiss = { change = null }) {
            change = null
            s.apply(o, v)
        }
    }
}

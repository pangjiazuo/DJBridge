package org.djbridge.mobile

import androidx.compose.runtime.*

data class Meter(val input: Int, val output: Int, val at: Long)

data class Attachment(val text: String, val at: Long)

class Telemetry {
    var soc by mutableStateOf<Double?>(null)
    var battery by mutableStateOf<Map<String, Int>>(emptyMap())
    var watts by mutableStateOf<Meter?>(null)
    var lastReading by mutableLongStateOf(0)
    val meters = mutableStateMapOf<String, Meter>()
    val accessories = mutableStateMapOf<String, Attachment>()
    var options by mutableStateOf<List<Option>>(emptyList())
    var info by mutableStateOf<Map<String, String>>(emptyMap())
    var packs by mutableStateOf<Map<String, String>>(emptyMap())
    val lamp
        get() = Lamp.from(options)

    val temperature
        get() =
            if ((battery["thermal"] ?: 0) > 0) battery["temp"]?.let { fmt("%.1f °C", it / 100.0) }
            else null

    private var batteryAt = 0L
    private val nextOptions = mutableMapOf<Int, Option>()
    private val nextInfo = sortedMapOf<String, String>()
    private val nextPacks = sortedMapOf<String, String>()

    fun expire(now: Long) {
        if (soc != null && now - batteryAt > 25000) {
            soc = null
            battery = emptyMap()
        }
        if (now - (watts?.at ?: now) > 25000) watts = null
        meters.filterValues { now - it.at > 25000 }.keys.forEach { meters.remove(it) }
        accessories.filterValues { now - it.at > 15000 }.keys.forEach { accessories.remove(it) }
    }

    private fun fields(parts: List<String>) =
        parts
            .drop(1)
            .filter { '=' in it }
            .associate { it.substringBefore('=') to it.substringAfter('=') }

    fun live(f: List<String>, now: Long) {
        val values = fields(f)
        fun number(key: String) = values[key]?.removeSuffix("W")?.toIntOrNull()?.takeIf { it >= 0 }
        values["soc"]
            ?.removeSuffix("%")
            ?.toDoubleOrNull()
            ?.takeIf { it in 0.0..100.0 }
            ?.let {
                soc = it
                batteryAt = now
                battery =
                    values.mapNotNull { (k, v) -> v.toIntOrNull()?.let { n -> k to n } }.toMap()
                lastReading = System.currentTimeMillis()
            }
        val meter = Meter(number("input") ?: return, number("output") ?: return, now)
        val index = number("meter_seq")
        if (index == null) watts = meter
        else {
            val type = kinds.indexOf(f[1])
            if (type > 0) meters["${titles[type]} $index"] = meter
        }
        lastReading = System.currentTimeMillis()
    }

    fun accessory(f: List<String>, now: Long) {
        val n = f.drop(1).map { it.toIntOrNull() ?: return }
        if (n.size < 3 || n[0] !in 1..8) return
        val port = "${titles[n[0]]} ${n[1]}"
        if (f[0] == "ATT" && n.size == 3 && n[2] in 1..5) {
            accessories[port] = Attachment(attachments[n[2]], now)
        } else if (n.size == 8 && n[3] in 1..3) {
            val label = port + " · " + listOf("", "光伏", "车充", "电网")[n[3]] + n[2]
            fun value(i: Int) =
                "${n[i]} W" + if (n[i + 2] > 0) fmt(" %.2f V", n[i + 2] / 100.0) else ""
            val text = buildList {
                if (n[4] > 0 || n[5] == 0) add("输入 " + value(4))
                if (n[5] > 0) add("输出 " + value(5))
            }
            accessories[label] = Attachment(text.joinToString("\n"), now)
        }
    }

    fun begin() {
        nextOptions.clear()
        nextInfo.clear()
        nextPacks.clear()
    }

    fun detail(line: String, f: List<String>) {
        when (f[0]) {
            "OPT" -> Option.parse(line)?.let { nextOptions[it.id] = it }
            "INFO" -> nextInfo.putAll(fields(f).filterValues { it != "-" })
            "PACK" ->
                if (f.size == 7) {
                    val pct = f[2].toDoubleOrNull() ?: return
                    val temp = f[5].toIntOrNull() ?: return
                    nextPacks[f[1]] =
                        fmt("%.1f%% · %s Wh · %s 次", pct / 100, f[3], f[4]) +
                            (if (temp != 32767) fmt(" · %.1f°C", temp / 100.0) else "") +
                            (if (f[6] != "-") " · ${f[6]}" else "")
                }
        }
    }

    fun finish(ok: Boolean) {
        if (!ok) begin()
        options = nextOptions.values.sortedBy { it.id }
        info = nextInfo.toMap()
        packs = nextPacks.toMap()
    }
}

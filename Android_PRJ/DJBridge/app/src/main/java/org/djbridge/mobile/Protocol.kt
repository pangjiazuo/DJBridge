package org.djbridge.mobile

import java.util.Base64
import java.util.Locale
import java.util.TimeZone

val boardPattern = Regex("(MiniBridge|DJBridge)-[0-9A-F]{4}")
val macPattern = Regex("([0-9A-F]{2}:){5}[0-9A-F]{2}")
val credential = Regex("[0-9A-Fa-f]{32}")
val models =
    mapOf(
        "98" to "Power 1000 Mini",
        "97" to "Power 1000 V2",
        "94" to "Power 2000",
        "9E" to "Power Auro 2000 Elite",
        "91" to "Power 1000",
    )
val kinds = listOf("", "GRID", "AC", "USB-A", "USB-C", "SDC", "LITE", "CAR", "XT60")
val titles = listOf("", "交流输入", "交流输出", "USB-A", "USB-C", "SDC", "SDC Lite", "车充", "XT60", "照明灯")
val attachments = listOf("", "车充线", "光伏适配器", "1 kW 车充", "1.8 kW 光伏车充", "PoE 线")

fun fmt(pattern: String, vararg args: Any) = String.format(Locale.ROOT, pattern, *args)

fun zone() = TimeZone.getDefault().getOffset(System.currentTimeMillis()) / 900000 + 48

fun ByteArray.hex() = joinToString("") { fmt("%02X", it) }

fun String.unhex(): ByteArray {
    require(length % 2 == 0 && matches(Regex("[a-fA-F0-9]+")))
    return ByteArray(length / 2) { substring(2 * it, 2 * it + 2).toInt(16).toByte() }
}

fun String.b64() = Base64.getEncoder().encodeToString(toByteArray())

fun parseName(hex: String): String? =
    runCatching {
            require(hex.length in 2..64)
            val raw = hex.unhex()
            require(raw.all { (it.toInt() and 255) >= 32 && it.toInt() != 127 })
            raw.decodeToString(throwOnInvalidSequence = true)
        }
        .getOrNull()

fun networkCommand(ssid: String, password: String): String? =
    if (
        ssid.toByteArray().size in 1..32 &&
            password.toByteArray().size in 8..63 &&
            '\u0000' !in ssid &&
            '\u0000' !in password
    )
        "ntpset ${ssid.b64()} ${password.b64()}"
    else null

class Lines {
    private val buffer = StringBuilder()

    fun ingest(data: ByteArray) = buildList {
        for (byte in data) {
            if (byte.toInt() == 10) {
                add(buffer.toString())
                buffer.clear()
            } else {
                require(byte.toInt() in 32..126 && buffer.length < 189)
                buffer.append(byte.toInt().toChar())
            }
        }
    }
}

data class Target(val type: Int, val seq: Int) {
    val title
        get() = titles[type] + if (type == 9) "" else " $seq"

    val valid
        get() = (type in 2..7 && seq in 0..255) || (type == 9 && seq == 0)
}

data class Port(val target: Target, val enabled: Boolean?, val offered: Boolean) {
    val title
        get() = target.title

    val command
        get(): String? {
            if (!offered || enabled == null) return null
            val token =
                when (target.type) {
                    3 -> "A"
                    4 -> "C"
                    else -> target.type.toString()
                }
            return "confirm $token ${target.seq} ${if (enabled) "off" else "on"}"
        }

    val expected
        get() =
            "CONFIRMED ${kinds[target.type]} seq=${target.seq} state=${if (enabled == true) "OFF" else "ON"}"

    companion object {
        private val pattern = Regex("""(\S+) seq=(\d+) state=(ON|OFF|UNKNOWN) control=(YES|NO)""")

        fun parse(s: String): Port? {
            val (name, n, state, control) = pattern.matchEntire(s)?.destructured ?: return null
            val type = kinds.indexOf(name)
            val seq = n.toIntOrNull() ?: return null
            if (type < 1 || seq !in 0..255) return null
            val on =
                when (state) {
                    "ON" -> true
                    "OFF" -> false
                    else -> null
                }
            return Port(Target(type, seq), on, on != null && control == "YES" && type in 2..7)
        }
    }
}

class Snapshot {
    val rows = mutableListOf<Port>()
    private var bad = false
    private var validated = false
    val complete
        get() = validated && !bad

    fun accept(s: String) {
        if (validated) bad = true
        if (s.startsWith("CAPS ")) {
            val f = s.split(' ')
            validated =
                f.size == 5 &&
                    f[1] in listOf("rule11=0", "rule11=1") &&
                    f[2] in listOf("rule21=0", "rule21=1") &&
                    f[3] in listOf("ports=${rows.size}", "usb=${rows.size}") &&
                    f[4] == "controllable=${rows.count { it.offered }}" &&
                    (f[1] == "rule11=1" || rows.none { it.offered && it.target.type in 3..6 })
            if (!validated) bad = true
        } else {
            val p = Port.parse(s)
            if (p == null || rows.any { it.target == p.target }) bad = true else rows.add(p)
        }
    }
}

fun duration(n: Int) =
    when {
        n == 0 -> "从不"
        n % 3600 == 0 -> "${n/3600} 小时"
        n % 60 == 0 -> "${n/60} 分钟"
        else -> "$n 秒"
    }

data class Option(val id: Int, val value: Int, val choices: List<Int>) {
    val accessory
        get() = id >= 100000

    val attachment
        get() =
            if (!accessory) ""
            else "${attachments[id/100000]} · ${titles[id/10000%10]} ${id%10000/10}"

    val title
        get() =
            if (accessory)
                listOf("车充", "模式", "车辆向电源充电功率", "电源向车辆充电功率", "最低车辆电压", "车辆充电电压", "自动切换电压")[id % 10]
            else
                listOf(
                    "",
                    "充电上限",
                    "放电下限",
                    "备用电量",
                    "备用电量比例",
                    "照明",
                    "亮度",
                    "充电功率",
                    "低电量提醒",
                    "设备待机",
                    "屏幕休眠",
                    "交流待机",
                )[id]

    val toggle
        get() = id == 3 || id == 8 || (accessory && id % 10 == 0)

    fun label(n: Int): String =
        when {
            toggle -> if (n == 1) "开" else "关"
            accessory && id % 10 == 1 ->
                when (n) {
                    1 -> "自动"
                    2 -> "车辆 → 电源"
                    else -> "电源 → 车辆"
                }
            id == 7 || (accessory && id % 10 in 2..3) -> "$n W"
            accessory -> fmt("%.2f V", n / 100.0)
            id == 5 ->
                when (n) {
                    1 -> "关闭"
                    2 -> "常亮"
                    else -> "SOS"
                }
            id >= 9 -> duration(n)
            else -> "$n%"
        }

    companion object {
        fun parse(s: String): Option? {
            if (!s.startsWith("OPT ")) return null
            val f = s.split(' ').drop(1).map { it.toIntOrNull() ?: return null }
            if (f.size < 4 || f.drop(1).any { it !in 0..86400 }) return null
            val (id, v, a, b) = f
            val choices =
                when (id) {
                    7 -> f.drop(2)
                    9,
                    11 -> listOf(1800, 3600, 10800, 18000, 43200, 0)
                    10 -> listOf(10, 30, 60, 300, 1800, 0)
                    in 1..8 ->
                        if (f.size == 4 && a <= b && b <= 100) (a..b).toList() else return null
                    in 100000..462556 ->
                        if (
                            f.size == 4 &&
                                id / 100000 in listOf(1, 3, 4) &&
                                id / 10000 % 10 in 5..6 &&
                                id % 10000 / 10 <= 255 &&
                                id % 10 <= 6 &&
                                a <= b &&
                                b <= 20000
                        )
                            (a..b).toList()
                        else return null
                    else -> return null
                }
            if (v !in choices || (id == 7 && choices.distinct().size != choices.size)) return null
            return Option(id, v, choices)
        }
    }
}

data class Lamp(val mode: Option, val brightness: Option) {
    val on
        get() = mode.value != 1

    val levels
        get() =
            brightness.choices.let {
                if (it.size <= 3) it else listOf(it.first(), it[it.size / 2], it.last())
            }

    companion object {
        fun from(options: List<Option>): Lamp? {
            val mode =
                options.find {
                    it.id == 5 && it.value in 1..3 && 1 in it.choices && 2 in it.choices
                } ?: return null
            return Lamp(mode, options.find { it.id == 6 && it.choices.size >= 2 } ?: return null)
        }
    }
}

val conditions =
    listOf(
        "定时",
        "电量降至",
        "电量升至",
        "输入功率降至",
        "输入功率升至",
        "输出功率降至",
        "输出功率升至",
        "每次启动 ESP32",
        "手机蓝牙连接后",
        "手机蓝牙断开后",
        "附近出现 Wi-Fi",
        "附近出现蓝牙",
        "附近蓝牙消失",
        "附近 Wi-Fi 消失",
    )
const val weekdays = "一二三四五六日"

data class Rule(
    val trigger: Int = 1,
    val value: Int = 20,
    val days: Int = 127,
    val target: Target = Target(4, 1),
    val on: Boolean = false,
    val enabled: Boolean = true,
    val name: String = "",
) {
    val action
        get() = (if (on) "开启 " else "关闭 ") + target.title

    val named
        get() = trigger in 10..13

    val bluetooth
        get() = trigger in 11..12

    val draft
        get() = bluetooth && name.isEmpty() && !enabled

    val daysLabel
        get() =
            if (days == 127) "每天"
            else
                "周" +
                    (0..6)
                        .filter { days and (1 shl it) != 0 }
                        .joinToString("、") { weekdays[it].toString() }

    val time
        get() = fmt("%02d:%02d", value / 60, value % 60)

    val summary
        get() =
            when (trigger) {
                0 -> "$daysLabel $time"
                in 1..2 -> "${conditions[trigger]} $value%"
                in 3..6 -> "${conditions[trigger]} $value W"
                in 7..9 -> conditions[trigger]
                else -> "${conditions[trigger]} · ${name.ifEmpty { "待设置" }}"
            }

    val valid
        get() =
            trigger in 0..13 &&
                target.valid &&
                days in 1..127 &&
                (if (trigger >= 7) value == 0 && days == 127
                else
                    value in
                        0..when (trigger) {
                                0 -> 1439
                                1,
                                2 -> 100
                                else -> 20000
                            }) &&
                (if (named)
                    draft || (name.length <= 32 && parseName(name.toByteArray().hex()) == name)
                else name.isEmpty())
}

object Plan {
    fun valid(rules: List<Rule>) =
        rules.size <= 6 &&
            rules.all { it.valid } &&
            rules.withIndex().none { (i, r) ->
                r.enabled &&
                    rules.take(i).any {
                        it.enabled &&
                            it.trigger == r.trigger &&
                            it.value == r.value &&
                            it.target == r.target &&
                            it.days and r.days != 0 &&
                            it.name == r.name
                    }
            }

    fun encode(rules: List<Rule>, timezone: Int = zone()): String {
        require(timezone in 0..104 && rules.size <= 6 && rules.all { it.valid })
        val bytes = mutableListOf(1, timezone, rules.size)
        for (r in rules) bytes +=
            listOf(
                r.trigger + (if (r.enabled) 128 else 0),
                r.value % 256,
                r.value / 256,
                r.days,
                r.target.type + (if (r.on) 128 else 0),
                r.target.seq,
            )
        return bytes.map { it.toByte() }.toByteArray().hex()
    }

    fun names(rules: List<Rule>) =
        rules.indices
            .filter { rules[it].name.isNotEmpty() }
            .associateWith { rules[it].name.toByteArray().hex() }

    fun cache(rules: List<Rule>) =
        (listOf(encode(rules)) + rules.map { it.name.toByteArray().hex() }).joinToString("|")

    fun restore(cache: String): List<Rule>? {
        val parts = cache.split('|')
        return decode(
            parts[0],
            parts
                .drop(1)
                .withIndex()
                .filter { it.value.isNotEmpty() }
                .associate { it.index to it.value },
        )
    }

    fun decode(s: String, names: Map<Int, String> = emptyMap()): List<Rule>? =
        runCatching {
                require(s.length in 6..78)
                val b = s.unhex().map { it.toInt() and 255 }
                require(
                    b[0] == 1 &&
                        b[1] <= 104 &&
                        b.size == 3 + 6 * b[2] &&
                        names.keys.all { it in 0 until b[2] }
                )
                List(b[2]) { j ->
                    val i = 3 + 6 * j
                    val name = names[j]?.let { requireNotNull(parseName(it)) }.orEmpty()
                    Rule(
                            b[i] and 127,
                            b[i + 1] + 256 * b[i + 2],
                            b[i + 3],
                            Target(b[i + 4] and 127, b[i + 5]),
                            b[i + 4] >= 128,
                            b[i] >= 128,
                            name,
                        )
                        .also { require(it.valid) }
                }
            }
            .getOrNull()
}

data class Fault(val id: Long, val timestamp: Long, val rule: Rule, val reason: String) {
    val description
        get() = (if (rule.trigger == 0) rule.time else rule.summary) + " · " + rule.action

    companion object {
        fun parse(s: String): Fault? =
            runCatching {
                    val f = s.split(' ')
                    val t = f[3].toInt()
                    require(f[0] == "FAULT" && f.size == (if (t >= 10) 10 else 9))
                    val id = f[1].toLong()
                    val date = f[2].toLong()
                    val p = f[5].toInt()
                    require(
                        id in 1..4294967295L &&
                            date in 0..4102444800L &&
                            p in 0..255 &&
                            f[7] == "11" &&
                            f[8].toInt() in 1..2
                    )
                    val rule =
                        Rule(
                            t,
                            f[4].toInt(),
                            target = Target(p and 127, f[6].toInt()),
                            on = p >= 128,
                            name = f.getOrNull(9)?.let(::parseName).orEmpty(),
                        )
                    require(rule.valid)
                    Fault(id, date * 1000, rule, if (f[8] == "1") "未连接电源" else "动作未确认")
                }
                .getOrNull()
    }
}

data class Radio(val name: String, val dbm: Int, val join: Boolean) {
    companion object {
        fun parse(s: String, kind: String): Radio? {
            val f = s.split(' ')
            if (f.size != 5 || f[0] != "RADIO" || f[1] != kind || f[3] !in listOf("0", "1"))
                return null
            val n = f[2].toIntOrNull()?.takeIf { it in -127..0 } ?: return null
            return Radio(parseName(f[4]) ?: return null, n, f[3] == "1")
        }
    }
}

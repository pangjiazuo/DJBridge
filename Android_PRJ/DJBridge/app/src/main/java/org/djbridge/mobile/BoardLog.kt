package org.djbridge.mobile

import java.time.Instant

/** Only export complete snapshots containing known event codes and numeric payloads. */
class BoardLog(val token: Int, private val firmware: String) {
    private var count = 0
    private var at = 0L
    private var last = 0L
    private val rows = mutableListOf<String>()
    private var done = false

    fun receive(line: String): String? {
        val f = line.split(' ')
        require(!done && f.size >= 3 && f[0] == "DLOG" && f[1].toInt() == token)
        if (f[2] == "BEGIN") {
            require(count == 0 && f.size == 5 && f[3].toInt() in 1..96 && f[4].toLong() >= 0)
            count = f[3].toInt()
            at = f[4].toLong()
            return null
        }
        require(count > 0)
        if (f[2] == "END") {
            require(f.size == 3 && rows.size == count)
            done = true
            return "DJBridge ESP32-C3   固件 $firmware\n导出时间 ${Instant.now()}\n本次启动后 $at ms · 最近 $count 条记录\n\n" +
                rows.joinToString("\n", postfix = "\n")
        }
        require(f.size == 7 && rows.size < count && f[2].toInt() == rows.size + 1)
        val ms = f[3].toLong()
        val code = f[4].toInt()
        val a = f[5].toLong()
        val b = f[6].toLong()
        require(ms in last..at && a in 0..0xffffffffL && b in 0..0xffffffffL)
        val note =
            when (code) {
                1 -> "启动，复位原因码 $a"
                2 -> "恢复 $a 条规则，自动连接" + if (b == 1L) "开启" else "关闭"
                3 -> "手机认证成功"
                4 -> "手机断开"
                5 -> "电源认证成功，型号代码 ${a.toString(16).uppercase()}"
                6 -> "电源连接中断，连接阶段 $a，会话阶段 $b"
                7 -> "端口 $a 个，无效端口表累计 $b 次"
                8 ->
                    "校时完成，来源 " +
                        (listOf("其他", "手机", "电源", "板载时钟", "网络").getOrNull(a.toInt()) ?: "其他")
                9 -> "已保存 $a 条自动化"
                10 ->
                    "规则 $a 开始执行，" +
                        (if (b and 128L == 0L) "关闭 " else "开启 ") +
                        (titles.getOrNull(b.toInt() and 127)?.takeIf { it.isNotEmpty() } ?: "未知动作")
                11 -> "规则 $a 回读成功，第 $b 次尝试"
                12 -> "规则 $a 未确认，第 $b 次尝试"
                13 -> "规则 $a 最终失败，" + if (b == 1L) "电源未连接" else "回读未确认"
                14,
                15 ->
                    (if (code == 14) "Wi-Fi" else "蓝牙") + "扫描" + if (b == 1L) "完成，$a 个名称" else "失败"
                16 ->
                    "网络校时" +
                        when (a) {
                            2L -> "成功"
                            3L -> "失败"
                            else -> "停止"
                        }
                17 -> "电源设置 $a " + if (b == 1L) "回读成功" else "未确认"
                18 -> "端口回读成功，类型 $a，序号 $b"
                19 -> "电源请求异常，会话阶段 $a，类型 $b"
                20 -> "电源${if (a == 1L) "在线" else "离线"}，规则 $b 条"
                21 -> "自动化回读累计成功 $a 次，未确认 $b 次"
                22 -> "可用内存 $a B，最低 $b B"
                23 -> "手机认证失败"
                24 -> "Wi-Fi 已关闭，累计 $a 次，扫描错误 $b 次"
                25 -> "搜索电源，发现 $a 台"
                else -> error("Invalid event")
            }
        last = ms
        rows.add("[+$ms ms] $note")
        return null
    }
}

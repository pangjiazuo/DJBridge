package org.djbridge.mobile

import androidx.compose.runtime.*
import kotlin.math.abs
import kotlin.random.Random

/** Board services that remain available while the power station is reconnecting. */
class Engine(private val host: Host, private val feature: () -> Int) {
    var networkSaved by mutableStateOf(false)
    var networkState by mutableStateOf("")
    var scanning by mutableStateOf("")
    var radioError by mutableStateOf(false)
    var radios by mutableStateOf<List<Radio>>(emptyList())
    private val found = mutableMapOf<String, Radio>()
    private var radioDeadline = 0L
    var clockSource by mutableIntStateOf(0)
    var clockTime by mutableLongStateOf(0)
    var clockStatus by mutableStateOf("")
    private var clockDeadline = 0L
    var historyStatus by mutableStateOf("")
    var failures by mutableStateOf<List<Fault>>(emptyList())
    var alert by mutableStateOf("")
    private var acknowledged = 0L
    private var shown = 0L
    private var historyDeadline = 0L
    private val history = mutableMapOf<Long, Fault>()
    private var transfer by mutableStateOf<BoardLog?>(null)
    val exporting
        get() = transfer != null

    private var logDeadline = 0L
    val joining
        get() = networkState == "正在校时…" || networkState == "正在连接…"

    private var networkDeadline = 0L

    fun start() {
        if (host.autoSync) sync() else host.send("time")
        requestHistory()
    }

    fun tick() {
        val now = host.now
        if (clockDeadline in 1..now) {
            clockDeadline = 0
            clockStatus = "未收到时间回读"
        }
        if (historyDeadline in 1..now) {
            historyDeadline = 0
            historyStatus = "未收到失败记录"
        }
        if (radioDeadline in 1..now) {
            clearScan()
            radioError = true
        }
        if (logDeadline in 1..now) logFailed()
        if (networkDeadline in 1..now) {
            networkDeadline = 0
            networkState = "未收到校时结果"
        }
    }

    fun sync() {
        if (feature() < 5) return
        clockStatus = "正在同步…"
        clockDeadline = host.now + 8000
        host.send("time ${System.currentTimeMillis()} ${zone()}")
    }

    fun requestHistory(clear: Boolean = false) {
        if (feature() < 5) return
        history.clear()
        historyDeadline = host.now + 8000
        host.send(if (clear) "clearfaults" else "faults")
    }

    fun showUnread() {
        if (!host.alertFailures) {
            alert = ""
            return
        }
        val unread = failures.filter { it.id > acknowledged }
        val latest = unread.firstOrNull() ?: return
        if (latest.id <= shown) return
        shown = latest.id
        alert =
            (if (unread.size > 1) "${unread.size} 条未读\n" else "") +
                "${latest.description}\n${latest.reason}，已重试 10 次。"
    }

    fun acknowledge() {
        alert = ""
        val id = failures.firstOrNull()?.id ?: return
        if (id <= acknowledged) return
        acknowledged = id
        host.send("seen $id")
    }

    fun scan(kind: String) {
        if (feature() < 8 || scanning.isNotEmpty() || joining || kind !in listOf("B", "W")) return
        clearScan()
        scanning = kind
        radioDeadline = host.now + 28000
        host.send("radio $kind")
    }

    fun clearScan() {
        scanning = ""
        found.clear()
        radios = emptyList()
        radioError = false
        radioDeadline = 0
    }

    fun join(ssid: String, password: String) {
        if (feature() < 6 || joining) return
        val cmd = networkCommand(ssid, password) ?: return
        networkState = "正在连接…"
        networkDeadline = host.now + 40000
        sync()
        host.send(cmd)
    }

    fun network(clear: Boolean) {
        if (feature() < 6 || !networkSaved || joining) return
        host.send(if (clear) "ntpclear" else "ntpnow")
    }

    fun export(version: String) {
        if (version.isEmpty() || exporting) return
        val token = Random.nextInt(1, 1000000000)
        transfer = BoardLog(token, version)
        logDeadline = host.now + 15000
        host.send("dlog $token")
    }

    private fun logFailed() {
        transfer = null
        logDeadline = 0
        host.message("未能导出 ESP32 日志，请确认连接后重试。")
    }

    fun handle(s: String, f: List<String>): Boolean {
        when (f[0]) {
            "DLOG" -> {
                val log = transfer ?: return true
                try {
                    log.receive(s)?.let {
                        logDeadline = 0
                        transfer = null
                        host.event("DJBridge", "ESP32 日志已读取")
                        host.export(it)
                    }
                } catch (_: Exception) {
                    logFailed()
                }
            }
            "OFFLINE" -> if (s == "OFFLINE DISABLED") host.message("请重新保存电源授权。")
            "RADIO" ->
                if (scanning.isNotEmpty() && f.getOrNull(1) == scanning) {
                    if (s == "RADIO $scanning DONE" || s == "RADIO $scanning ERROR") {
                        radioDeadline = 0
                        radioError = s.endsWith("ERROR")
                        radios =
                            if (radioError) emptyList()
                            else found.values.sortedByDescending { it.dbm }
                        found.clear()
                        scanning = ""
                    } else if (found.size < 24)
                        Radio.parse(s, scanning)?.let { found[it.name] = it }
                }
            "NET" -> {
                val state = f.getOrNull(2)?.toIntOrNull()
                if (state != null && state in 0..3 && f.size == 3) {
                    networkSaved = f[1] == "1"
                    networkState = listOf("", "正在校时…", "校时成功", "校时失败")[state]
                } else networkState = "保存失败"
                networkDeadline = if (joining) host.now + 40000 else 0
            }
            "TIME" -> {
                clockDeadline = 0
                val source = f.getOrNull(1)?.toIntOrNull()
                val ts = f.getOrNull(2)?.toLongOrNull()
                val z = f.getOrNull(3)?.toIntOrNull()
                if (
                    f.size != 4 ||
                        source == null ||
                        source !in 0..4 ||
                        ts == null ||
                        z == null ||
                        z !in 0..104 ||
                        (source != 0 && ts !in 1600000000000L..4102444800000L)
                )
                    clockStatus = "同步失败"
                else {
                    clockTime = if (source == 0) 0 else ts
                    clockSource = source
                    clockStatus =
                        if (
                            source == 1 &&
                                (abs(ts - System.currentTimeMillis()) > 10000 || z != zone())
                        )
                            "时间或时区不一致"
                        else ""
                    if (source == 1 && clockStatus.isEmpty()) host.event("DJBridge", "已回读手机时间")
                }
            }
            "FAULT" -> if (history.size < 16) Fault.parse(s)?.let { history[it.id] = it }
            "FAULTS" -> {
                historyDeadline = 0
                val newest = f.getOrNull(1)?.toLongOrNull()
                val ack = f.getOrNull(2)?.toLongOrNull()
                if (
                    f.size != 3 ||
                        newest == null ||
                        ack == null ||
                        ack !in 0..newest ||
                        (newest != ack && newest !in history)
                )
                    historyStatus = "失败记录不完整"
                else {
                    failures = history.values.sortedByDescending { it.id }
                    acknowledged = ack
                    historyStatus = ""
                    if (failures.isEmpty()) alert = ""
                    host.event("自动化", "失败记录 ${failures.size} 条")
                    showUnread()
                }
                history.clear()
            }
            "HISTORY" -> {
                historyDeadline = 0
                historyStatus = "DJBridge 存储失败"
            }
            "RETRY" -> host.event("自动化", "等待重试 ${f.last().toIntOrNull() ?: 0}")
            else -> return false
        }
        return true
    }
}

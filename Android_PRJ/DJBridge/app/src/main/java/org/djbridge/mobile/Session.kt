package org.djbridge.mobile

import androidx.compose.runtime.*

interface Host {
    val now: Long
    val autoSync: Boolean
    val alertFailures: Boolean

    fun send(command: String)

    fun stop(reason: String, retry: Boolean = false)

    fun event(area: String, text: String)

    fun message(text: String)

    fun read(key: String): String?

    fun save(key: String, value: String?): Boolean

    fun connected(station: String, model: String)

    fun export(text: String)
}

enum class Phase {
    PAIRING,
    SCANNING,
    LISTED,
    LINKING,
    KEY,
    AUTH,
    LOADING,
    ONLINE,
    SETTING,
}

enum class Task {
    NONE,
    READ_PLAN,
    SAVE_PLAN,
    READ_OPTIONS,
    WRITE_OPTION,
    FORGET,
    AUTO,
}

/** One authenticated connection. All events and deadlines are serialized on the main thread. */
class Session(private val host: Host, val name: String, private var restore: String? = null) {
    var phase by mutableStateOf(Phase.PAIRING)
    var task by mutableStateOf(Task.NONE)
    var station by mutableStateOf("")
    var model by mutableStateOf("98")
    var feature by mutableIntStateOf(0)
    var firmware by mutableStateOf("")
    var notice by mutableStateOf("")
    var ports by mutableStateOf<List<Port>>(emptyList())
    var pending by mutableStateOf<Port?>(null)
    var result by mutableStateOf("")
    var settingStatus by mutableStateOf("")
    var telemetry by mutableStateOf(Telemetry())
    val stations = mutableStateMapOf<String, String>()
    var supportsStore by mutableStateOf(false)
    var saved by mutableStateOf(false)
    var damaged by mutableStateOf(false)
    var known by mutableStateOf(false)
    val connected
        get() = phase >= Phase.LOADING

    val editable
        get() = phase == Phase.ONLINE && task == Task.NONE

    val boardConnected
        get() = phase != Phase.PAIRING

    val profile
        get() =
            when {
                task == Task.FORGET -> "正在删除…"
                saved -> "已保存到 DJBridge"
                damaged -> "读取失败"
                known -> "已保存到本机"
                else -> "未保存"
            }

    val targets
        get() =
            ports.filter { it.offered }.map { it.target } +
                if (feature >= 8 && telemetry.lamp != null) listOf(Target(9, 0)) else emptyList()

    val triggers
        get() =
            when {
                feature >= 8 -> (0..7).toList() + listOf(11, 12, 10, 13)
                feature == 7 -> (0..10).toList()
                feature == 6 -> (0..9).toList()
                else -> (0..7).toList()
            }

    private val id
        get() = "$name/$station"

    private var resumed = false
    private var saving = false
    private var nextKey: String? = null
    private var deadline = 0L
    private var expiredMessage = ""
    private var snapshot = Snapshot()
    private var loadTries = 0
    private var retryAt = 0L
    private var loaded = false
    private var confirmed = false
    private var optionOK = false
    private var lighting = false
    private var waitingAuto = false
    var rules by mutableStateOf<List<Rule>>(emptyList())
    var ruleStatus by mutableStateOf("")
    var needsSync by mutableStateOf(false)
    private var pendingPlan: List<Rule>? = null
    private val names = mutableMapOf<Int, String>()
    val engine = Engine(host) { feature }

    private fun timer(seconds: Int, text: String) {
        deadline = host.now + seconds * 1000
        expiredMessage = text
    }

    private fun cancelTimer() {
        deadline = 0
    }

    fun start() {
        timer(8, "DJBridge 未响应。")
        host.send("hello")
    }

    fun tick() {
        val now = host.now
        telemetry.expire(now)
        engine.tick()
        if (retryAt > 0 && now >= retryAt) {
            retryAt = 0
            if (phase == Phase.LOADING && task == Task.NONE) query()
        }
        if (deadline == 0L || now < deadline) return
        cancelTimer()
        if (task == Task.READ_PLAN || task == Task.SAVE_PLAN) {
            val read = task == Task.READ_PLAN
            task = Task.NONE
            pendingPlan = null
            ruleStatus = if (read) "未能读取规则，请重新连接。" else "保存状态未知，请重新连接确认。"
            if (read) readOptions()
        } else host.stop(expiredMessage)
    }

    fun scan() {
        if (phase != Phase.LISTED) return
        stations.clear()
        phase = Phase.SCANNING
        notice = ""
        timer(20, "电源扫描超时。")
        host.event("电源", "开始搜索电源")
        host.send("scan")
    }

    fun link(address: String) {
        val type = stations[address] ?: return
        if (phase != Phase.LISTED || type == "91") return
        model = type
        station = address
        phase = Phase.LINKING
        timer(35, "连接超时，请断开 DJI Home。")
        host.event("电源", "正在连接电源")
        host.send("link $address")
    }

    fun authorize(input: String? = null) {
        if (phase != Phase.KEY || task != Task.NONE) return
        val key = input ?: host.read("auth.$id")
        if (key == null || !key.matches(credential)) return host.message("请输入 32 位设备凭据。")
        saving = true
        nextKey = if (supportsStore) null else key
        auth("${if (supportsStore) "authsave" else "auth"} ${System.currentTimeMillis()} $key")
    }

    fun useSaved() {
        if (phase != Phase.KEY || !saved || task != Task.NONE) return
        saving = false
        auth("use ${System.currentTimeMillis()}")
    }

    private fun auth(cmd: String) {
        phase = Phase.AUTH
        timer(15, "电源认证超时。")
        host.event("授权", "开始验证电源")
        host.send(cmd)
    }

    fun forget() {
        if (!editable && !(phase == Phase.KEY && task == Task.NONE)) return
        if (!saved && !damaged) return remove()
        task = Task.FORGET
        timer(8, "删除结果未知，请重连确认。")
        host.send("forget")
    }

    private fun remove() {
        task = Task.NONE
        cancelTimer()
        host.save("rules.$id", null)
        if (host.read("last") == id) host.save("last", null)
        host.message(if (host.save("auth.$id", null)) "授权已删除。" else "未能清除本机授权。")
        host.stop("")
    }

    fun refresh(keep: Boolean = false) {
        if (!editable) return
        if (!keep) result = ""
        loadTries = 0
        query()
    }

    private fun query() {
        phase = Phase.LOADING
        snapshot = Snapshot()
        notice = ""
        timer(16, "端口查询超时。")
        host.event("端口", "查询端口")
        host.send("ports")
    }

    fun toggle(p: Port) {
        if (!editable || p !in ports) return
        val cmd = p.command ?: return
        phase = Phase.SETTING
        pending = p
        result = ""
        confirmed = false
        timer(90, "回读超时，结果未知。")
        host.event("端口", p.title + if (p.enabled == true) " 请求关闭" else " 请求开启")
        host.send(cmd)
    }

    fun readOptions() {
        if (!editable || feature < 4) return
        task = Task.READ_OPTIONS
        telemetry.begin()
        optionOK = false
        timer(10, "读取设置超时。")
        host.send("details")
    }

    fun apply(o: Option, value: Int) {
        if (
            !editable ||
                o !in telemetry.options ||
                value !in o.choices ||
                (value == o.value && !(o.id == 6 && telemetry.lamp?.mode?.value != 2))
        )
            return
        task = Task.WRITE_OPTION
        optionOK = false
        lighting = o.id in 5..6
        settingStatus = "正在确认…"
        timer(46, "设置结果未知，请重新连接。")
        host.event("电源", "请求修改设置 ${o.id}")
        host.send("cfg ${o.id} $value")
    }

    private fun loadPlan() {
        names.clear()
        task = Task.READ_PLAN
        timer(8, "")
        host.send("plan")
    }

    fun replace(list: List<Rule>): Boolean {
        if (!editable || feature < 5) return false
        if (!Plan.valid(list)) {
            ruleStatus = "规则重复或冲突。"
            return false
        }
        if (list.any { it.trigger !in triggers || (it.enabled && it.target !in targets) }) {
            ruleStatus = "当前设备不支持此条件或动作。"
            return false
        }
        task = Task.SAVE_PLAN
        pendingPlan = list.toList()
        ruleStatus = "正在保存…"
        names.clear()
        timer(8, "")
        Plan.names(list).forEach { (i, hex) -> host.send("wn $i $hex") }
        host.send("plan " + Plan.encode(list))
        return true
    }

    private fun gotPlan(body: String) {
        val read = task == Task.READ_PLAN
        if (!read && task != Task.SAVE_PLAN) return
        cancelTimer()
        val list = Plan.decode(body, names)
        val expected = pendingPlan
        task = Task.NONE
        pendingPlan = null
        if (
            list != null &&
                (read ||
                    (expected != null &&
                        Plan.encode(expected) == body &&
                        Plan.names(expected) == names))
        ) {
            rules = list
            host.save("rules.$id", Plan.cache(list))
            needsSync = list.isNotEmpty() && Plan.encode(list) != body
            ruleStatus =
                when {
                    needsSync -> "时区有变，请重新保存规则。"
                    read -> ""
                    else -> "已保存到 DJBridge。"
                }
            host.event("自动化", "已回读规则 ${list.size} 条")
        } else ruleStatus = if (body == "NOAUTH") "请先将电源授权保存到 DJBridge。" else "DJBridge 未确认保存。"
        names.clear()
        if (read) readOptions()
    }

    private fun hello(line: String) {
        if (line.endsWith(" 5") || line.startsWith("ATTACHED5 ")) {
            if (feature < 5) {
                feature = 5
                engine.start()
            }
        } else if (line == "HELLO 4" || line.startsWith("ATTACHED ")) feature = 4
        cancelTimer()
        host.event("DJBridge", "加密认证成功")
        if (line == "RECOVER 5" || line == "REAUTH 5") {
            if (pending != null || task == Task.WRITE_OPTION) host.message("连接中断，请检查电源状态。")
            pending = null
            nextKey = null
            saving = false
            pendingPlan = null
            resumed = false
            saved = false
            known = false
            damaged = false
            loaded = false
            task = Task.NONE
            telemetry = Telemetry()
            station = ""
            ports = emptyList()
            rules = emptyList()
            ruleStatus = ""
            settingStatus = ""
            result = ""
            retryAt = 0
            if (line == "RECOVER 5") {
                phase = Phase.LINKING
                notice = "DJBridge 正在重连电源"
                return
            }
            restore = null
            host.message("请重新授权电源。")
        }
        if (line.startsWith("ATTACHED")) {
            val f = line.split(' ')
            if (f.size != 3 || !f[1].matches(macPattern) || f[2] !in models || f[2] == "91")
                return host.stop("DJBridge 响应无效。")
            station = f[1]
            model = f[2]
            supportsStore = true
            saved = true
            resumed = true
            phase = Phase.AUTH
            timer(25, "恢复会话超时。")
            host.send("resume")
        } else {
            phase = Phase.LISTED
            scan()
        }
    }

    private fun authorized() {
        host.connected(station, model)
        if (saving && supportsStore) host.message("DJBridge 未确认保存，请重新连接后查看。")
        if (saving && nextKey != null) {
            known = host.save("auth.$id", nextKey)
            if (!known) host.message("授权成功，未能保存凭据。")
        }
        nextKey = null
        saving = false
        restore = null
        loadTries = 0
        rules = Plan.restore(host.read("rules.$id").orEmpty()).orEmpty()
        phase = Phase.LOADING
        notice = ""
        snapshot = Snapshot()
        timer(16, "端口查询超时。")
        host.event("授权", "电源授权成功")
    }

    private fun ready() {
        cancelTimer()
        val old = task
        task = Task.NONE
        when (old) {
            Task.WRITE_OPTION -> {
                if (optionOK) settingStatus = "已回读确认。"
                else {
                    if (lighting) host.message("未确认灯光状态，请刷新。")
                    if (settingStatus == "正在确认…") settingStatus = "未确认设置，请刷新。"
                }
                host.event("电源", settingStatus)
                readOptions()
            }
            Task.READ_OPTIONS -> telemetry.finish(optionOK)
            else ->
                if (phase == Phase.SETTING) {
                    if (confirmed) result = "" else if (result.isEmpty()) result = "状态未确认，请刷新。"
                    host.event("端口", if (confirmed) "端口回读成功" else result)
                    pending = null
                    phase = Phase.ONLINE
                    refresh(true)
                } else {
                    if ((!snapshot.complete || snapshot.rows.isEmpty()) && loadTries < 3) {
                        retryAt = host.now + listOf(500, 1200, 2500)[loadTries++]
                        host.event("端口", "自动补读端口 $loadTries")
                        return
                    }
                    ports = if (snapshot.complete) snapshot.rows.toList() else emptyList()
                    notice =
                        if (!snapshot.complete) "端口信息不完整。"
                        else if (ports.isEmpty()) "未检测到可用端口。" else ""
                    phase = Phase.ONLINE
                    host.event("端口", "端口 ${ports.size} 个，可控 ${ports.count { it.offered }} 个")
                    if (feature >= 4) {
                        if (!loaded) {
                            loaded = true
                            loadPlan()
                        } else if (result.isEmpty()) readOptions()
                    }
                }
        }
    }

    private fun automation(s: String) {
        when {
            s.startsWith("AUTO START ") -> {
                task = Task.AUTO
                waitingAuto = false
                confirmed = false
                lighting = false
                retryAt = 0
                snapshot = Snapshot()
                timer(100, "自动化结果未知，请重新连接。")
                host.event("自动化", "DJBridge 执行规则")
            }
            s == "AUTO DONE" -> {
                cancelTimer()
                task = Task.NONE
                phase = Phase.ONLINE
                pending = null
                result = if (confirmed) "自动化已确认。" else ""
                host.event("自动化", if (confirmed) "状态已回读" else "状态未确认")
                if (!snapshot.complete) refresh(true) else if (lighting) readOptions()
            }
            s == "READY" && !waitingAuto -> waitingAuto = true
            s == "READY" && snapshot.complete -> ports = snapshot.rows.toList()
            s.startsWith("CONFIG ") -> {
                lighting = true
                confirmed = s == "CONFIG OK"
            }
            s.startsWith("CONFIRMED ") || s.startsWith("ALREADY ") -> confirmed = true
            waitingAuto && (s.contains(" seq=") || s.startsWith("CAPS ")) -> snapshot.accept(s)
        }
    }

    fun receive(s: String) {
        val f = s.split(' ')
        when {
            s.startsWith("ERROR") ||
                s.startsWith("STOP") ||
                s in listOf("DISCONNECTED", "RESET_REQUIRED") ->
                host.stop(
                    when {
                        "rejected" in s -> "授权失败，请核对凭据。"
                        "MTU" in s -> "蓝牙传输长度不足。"
                        else -> "连接中断，请断开 DJI Home 后重试。"
                    }
                )
            (phase == Phase.PAIRING &&
                (s in listOf("HELLO", "HELLO 4", "HELLO 5") || s.startsWith("ATTACHED "))) ||
                s.startsWith("ATTACHED5 ") ||
                s in listOf("RECOVER 5", "REAUTH 5") -> hello(s)
            feature >= 5 && s in listOf("FEATURE 6", "FEATURE 7", "FEATURE 8") ->
                feature = s.last().digitToInt()
            feature >= 5 && s.matches(Regex("FIRMWARE [0-9.]{1,16} LOG1")) -> firmware = f[1]
            feature >= 5 && engine.handle(s, f) -> Unit
            task == Task.FORGET && s == "FORGOTTEN" -> remove()
            task == Task.FORGET && s == "FORGET FAILED" -> {
                cancelTimer()
                task = Task.NONE
                host.message("DJBridge 删除失败。")
            }
            s.startsWith("LIVE ") && connected -> telemetry.live(f, host.now)
            f[0] in listOf("ATT", "INLET") -> telemetry.accessory(f, host.now)
            f[0] == "WNAME" && f.size == 3 && task in listOf(Task.READ_PLAN, Task.SAVE_PLAN) ->
                f[1].toIntOrNull()?.takeIf { it in 0..5 }?.let { names[it] = f[2] }
            s.startsWith("PLAN ") -> gotPlan(s.drop(5))
            s == "BUSY" -> {
                if (task == Task.AUTO) return
                if (task == Task.SAVE_PLAN || task == Task.READ_PLAN) ruleStatus = "DJBridge 忙，请重试。"
                if (connected) phase = Phase.ONLINE
                if (phase == Phase.ONLINE || task == Task.FORGET) {
                    cancelTimer()
                    task = Task.NONE
                    pending = null
                    pendingPlan = null
                    host.message("设备忙，请重试。")
                }
            }
            connected && (s.startsWith("AUTO START ") || task == Task.AUTO) -> automation(s)
            task == Task.READ_OPTIONS || task == Task.WRITE_OPTION ->
                when {
                    s.startsWith("CONFIG ") -> {
                        optionOK = s in listOf("CONFIG OK", "CONFIG LIST")
                        if (!optionOK)
                            settingStatus =
                                if (s == "CONFIG BLOCKED") "设备状态已变，未执行。" else "未确认设置，请刷新。"
                    }
                    s == "READY" -> ready()
                    task == Task.READ_OPTIONS -> telemetry.detail(s, f)
                }
            phase == Phase.SCANNING -> {
                if (
                    f[0] == "FOUND" &&
                        f.size == (if (feature >= 4) 3 else 2) &&
                        f[1].matches(macPattern)
                ) {
                    val type = f.getOrElse(2) { "98" }
                    if (type in models) stations[f[1]] = type
                } else if (s == "SCAN_DONE") {
                    cancelTimer()
                    phase = Phase.LISTED
                    host.event("电源", "搜索完成，设备数 ${stations.size}")
                    if (stations.isEmpty()) notice = "未找到电源，请断开 DJI Home 后重试。"
                    restore?.let {
                        if (it in stations && stations[it] == host.read("model")) link(it)
                        else restore = null
                    }
                }
            }
            phase == Phase.LINKING &&
                s in
                    listOf(
                        "SUBSCRIBED",
                        "SUBSCRIBED STORED",
                        "SUBSCRIBED EMPTY",
                        "SUBSCRIBED DAMAGED",
                    ) -> {
                cancelTimer()
                supportsStore = s != "SUBSCRIBED"
                saved = s == "SUBSCRIBED STORED"
                damaged = s == "SUBSCRIBED DAMAGED"
                known = host.read("auth.$id")?.matches(credential) == true
                phase = Phase.KEY
                if (restore == station && !damaged) {
                    if (saved) useSaved() else if (known) authorize()
                }
            }
            phase == Phase.AUTH ->
                when {
                    s == "PROFILE UNAVAILABLE" -> {
                        cancelTimer()
                        saved = false
                        damaged = true
                        phase = Phase.KEY
                        host.message("无法读取已有授权，请重新授权。")
                    }
                    saving && supportsStore && s == "SAVED OK" -> {
                        saved = true
                        damaged = false
                        saving = false
                        known = !host.save("auth.$id", null)
                        if (known) host.message("未能清除本机旧凭据。")
                    }
                    saving && supportsStore && s == "SAVE FAILED" -> {
                        saving = false
                        host.message("本次授权成功，但未能保存到 DJBridge。")
                    }
                    s == (if (resumed) "RESUMED" else "AUTH OK") -> authorized()
                }
            phase == Phase.LOADING || phase == Phase.SETTING ->
                when {
                    s == "READY" -> ready()
                    s == pending?.expected -> confirmed = true
                    s.startsWith("ALREADY ") -> result = "状态未变。"
                    s.startsWith("BLOCKED ") -> result = "端口已变更，未执行。"
                    s.startsWith("UNCONFIRMED ") -> result = "状态未确认，请刷新。"
                    s.startsWith("CAPS ") || s.contains(" seq=") -> snapshot.accept(s)
                }
        }
    }
}

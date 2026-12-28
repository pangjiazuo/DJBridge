package org.djbridge.mobile

import android.annotation.SuppressLint
import android.app.*
import android.bluetooth.BluetoothManager
import android.content.*
import android.location.LocationManager
import android.os.*
import androidx.compose.runtime.*
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter

class DJApp : Application() {
    val bridge by lazy { Bridge(this) }
}

fun stamp(ms: Long, pattern: String = "MM月dd日 HH:mm:ss"): String =
    Instant.ofEpochMilli(ms)
        .atZone(ZoneId.systemDefault())
        .format(DateTimeFormatter.ofPattern(pattern))

class Bridge(val context: Context) : Host {
    val identity = Identity(context)
    private val ble = Ble(context, this)
    private val pref = context.getSharedPreferences("prefs", Context.MODE_PRIVATE)
    private val handler = Handler(Looper.getMainLooper())
    private var foreground = false
    private var manual = false
    private var restoring = false
    private var lostCount = 0
    private var address = ""
    private var lastUpdate = mutableMapOf<String, Long>()
    private val service
        get() = Intent(context, ConnectionService::class.java)

    override val now
        get() = SystemClock.elapsedRealtime()

    val settings = mutableStateMapOf<String, Boolean>()
    val autoConnect
        get() = settings["auto"] == true

    override val autoSync
        get() = settings["sync"] == true

    override val alertFailures
        get() = settings["alerts"] == true

    var joining by mutableStateOf(false)
        private set
    var releasing by mutableStateOf(false)
        private set
    var supportsPairing by mutableStateOf(false)
    private val releaseTimeout = Runnable { if (releasing) stop("解绑未确认，请重连后核对。") }
    var paired by mutableStateOf(identity.boardName)
    var session by mutableStateOf<Session?>(null)
    var scanning by mutableStateOf(false)
    val nearby = mutableStateMapOf<String, Nearby>()
    var notice by mutableStateOf("")
    var popup by mutableStateOf("")
    var boardLog by mutableStateOf<String?>(null)
    var preview by mutableStateOf(false)
    var logs by
        mutableStateOf(pref.getString("logs", "").orEmpty().lines().filter { it.isNotEmpty() })
    private val stopScan = Runnable { endScan() }
    private val tick =
        object : Runnable {
            override fun run() {
                if (session == null || preview) return
                session?.tick()
                handler.postDelayed(this, 500)
            }
        }

    init {
        for (name in listOf("auto", "sync", "alerts", "refresh", "meters", "estimate")) settings[
            name] = pref.getBoolean(name, true)
        event("应用", "启动")
        val folder = context.cacheDir.resolve("exports")
        folder
            .listFiles()
            ?.filter { System.currentTimeMillis() - it.lastModified() > 86400000 }
            ?.forEach { it.delete() }
    }

    fun setting(key: String, on: Boolean) {
        settings[key] = on
        if (!preview) pref.edit().putBoolean(key, on).apply()
        if (key == "sync" && on) session?.engine?.sync()
        if (key == "alerts") session?.engine?.showUnread()
        if (key == "auto" && !preview) {
            observeBoard(context, read("address"), on)
            if (on && session == null) {
                endScan()
                search(true)
            }
        }
        if (key == "auto" && !on && restoring && session?.phase == Phase.PAIRING) disconnect()
    }

    override fun event(area: String, text: String) {
        logs =
            (logs +
                    "${stamp(System.currentTimeMillis(),"yyyy-MM-dd HH:mm:ss.SSS Z")} [$area] $text")
                .takeLast(500)
        if (!preview) pref.edit().putString("logs", logs.joinToString("\n")).apply()
    }

    fun clearLogs() {
        logs = emptyList()
        if (!preview) {
            pref.edit().remove("logs").apply()
            context.cacheDir.resolve("exports").listFiles()?.forEach { it.delete() }
        }
    }

    fun logText() =
        "DJBridge ${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})\nAndroid ${Build.VERSION.RELEASE}\n导出时间 ${stamp(System.currentTimeMillis(),"yyyy-MM-dd HH:mm:ss.SSS Z")}\n\n" +
            logs.joinToString("\n", postfix = "\n")

    override fun message(text: String) {
        popup = text
    }

    override fun export(text: String) {
        boardLog = text
    }

    override fun read(key: String) = runCatching { identity.read(key) }.getOrNull()

    override fun save(key: String, value: String?) =
        runCatching { if (value == null) identity.remove(key) else identity.save(key, value) }
            .getOrDefault(false)

    override fun connected(station: String, model: String) {
        restoring = false
        lostCount = 0
        save("last", "${session?.name}/$station")
        save("model", model)
        save("address", address)
        if (autoConnect) observeBoard(context, address, true)
    }

    override fun send(command: String) {
        if (!preview && !releasing && session != null) ble.send(command)
    }

    fun cached(): List<Rule> =
        read("last")?.let { Plan.restore(read("rules.$it").orEmpty()) }.orEmpty()

    fun active() {
        if (foreground || preview) return
        foreground = true
        val s = session
        if (s == null && !scanning && !manual) search(true)
        if (s == null) return
        s.telemetry.expire(now)
        if (s.feature >= 5) {
            if (autoSync) s.engine.sync()
            s.engine.requestHistory()
        }
        if (settings["refresh"] == true && s.editable) s.refresh()
    }

    fun wake(discovered: String) {
        if (
            manual ||
                !autoConnect ||
                preview ||
                session != null ||
                paired == null ||
                scanning ||
                !discovered.equals(read("address"), true) ||
                read("last")?.startsWith("$paired/") != true
        )
            return
        runCatching { context.startForegroundService(service) }
        connect(Nearby(discovered, requireNotNull(paired), 0, true), true)
    }

    fun background() {
        foreground = false
        if (scanning) endScan()
    }

    @SuppressLint("MissingPermission")
    fun search(restore: Boolean = false) {
        if (session != null || scanning || preview) return
        manual = false
        notice = ""
        nearby.clear()
        lastUpdate.clear()
        try {
            val adapter = context.getSystemService(BluetoothManager::class.java)?.adapter
            if (adapter == null) {
                notice = "本机蓝牙不可用。"
                return
            }
            if (!adapter.isEnabled) {
                notice = "请打开蓝牙。"
                return
            }
            val addr = read("address")
            val board = paired
            if (
                restore &&
                    autoConnect &&
                    board != null &&
                    addr != null &&
                    addr.matches(macPattern) &&
                    read("last")?.startsWith("$board/") == true
            ) {
                connect(Nearby(addr, board, 0, true), true)
                return
            }
            if (
                Build.VERSION.SDK_INT < 31 &&
                    context.getSystemService(LocationManager::class.java)?.isLocationEnabled != true
            ) {
                notice = "请打开系统定位服务以搜索蓝牙设备。"
                return
            }
            scanning = true
            event("蓝牙", "开始搜索")
            ble.scan()
            handler.postDelayed(stopScan, 12000)
        } catch (_: SecurityException) {
            stop("请允许蓝牙访问。")
        } catch (_: Exception) {
            stop("无法启动蓝牙搜索。")
        }
    }

    fun endScan() {
        handler.removeCallbacks(stopScan)
        ble.endScan()
        if (!scanning) return
        scanning = false
        notice =
            if (nearby.isEmpty()) "未找到 DJBridge。"
            else if (paired == null) "靠近小板，选择设备并点「绑定」。"
            else if (nearby.values.none { it.matched }) "未发现已绑定的 DJBridge。" else ""
        event("蓝牙", "搜索结束，设备数 ${nearby.size}")
    }

    fun discovered(item: Nearby) {
        if (!scanning) return
        val old = nearby[item.address]
        if (old?.name == item.name && now - (lastUpdate[item.address] ?: 0) < 1000) return
        if (old == null)
            event(
                "DJBridge",
                (if (item.matched) "发现已绑定的 DJBridge" else "发现其他 DJBridge") + " ${item.dbm} dBm",
            )
        lastUpdate[item.address] = now
        nearby[item.address] = item
    }

    fun completeBinding(key: ByteArray) {
        check(joining && paired == null)
        val name = requireNotNull(session).name
        identity.enroll(name, key)
        paired = name
        joining = false
        event("DJBridge", "蓝牙绑定成功")
        message("已绑定 $name")
    }

    fun releaseBoard() {
        if (session?.boardConnected != true || !supportsPairing || preview || releasing) return
        manual = true
        releasing = true
        handler.postDelayed(releaseTimeout, 8000)
        ble.send("release-phone")
    }

    fun completeRelease() {
        if (!releasing) return
        disconnect()
        clearLocal()
    }

    fun clearLocal() {
        if (session != null || preview) return
        endScan()
        observeBoard(context, read("address"), false)
        if (!identity.clearBoard()) return message("清除失败，请重试。")
        paired = null
        nearby.clear()
        notice = ""
        message("已移除手机绑定记录。")
    }

    fun connect(item: Nearby, restore: Boolean = false, enroll: Boolean = false) {
        if (session != null || preview || (!enroll && !item.matched)) return
        if (enroll && (restore || paired != null || item.matched || !item.name.matches(boardPattern))) return
        val name = if (enroll) item.name else paired ?: return
        joining = enroll
        endScan()
        manual = false
        address = item.address
        restoring = restore
        if (!restore) lostCount = 0
        notice = if (restore) "等待 DJBridge…" else ""
        session = Session(this, name, if (restore) read("last")?.substringAfter('/') else null)
        try {
            if (foreground) context.startForegroundService(service)
            ble.connect(address, restore)
            handler.removeCallbacks(tick)
            handler.postDelayed(tick, 500)
        } catch (_: Exception) {
            stop("连接失败，请检查蓝牙权限后重试。")
        }
    }

    fun disconnect() {
        manual = true
        event("DJBridge", "手动断开")
        stop("")
    }

    override fun stop(reason: String, retry: Boolean) {
        val old = session
        val interrupted =
            old?.pending != null ||
                old?.task in listOf(Task.WRITE_OPTION, Task.FORGET, Task.SAVE_PLAN)
        val again =
            old != null &&
                !manual &&
                autoConnect &&
                retry &&
                !interrupted &&
                !preview &&
                lostCount < 3 &&
                address.isNotEmpty() &&
                address == read("address") &&
                paired != null &&
                runCatching {
                        @SuppressLint("MissingPermission")
                        val enabled =
                            context
                                .getSystemService(BluetoothManager::class.java)
                                ?.adapter
                                ?.isEnabled
                        enabled == true
                    }
                    .getOrDefault(false)
        handler.removeCallbacks(tick)
        handler.removeCallbacks(releaseTimeout)
        joining = false
        releasing = false
        supportsPairing = false
        endScan()
        ble.close()
        session = null
        nearby.clear()
        notice = reason
        if (reason.isNotEmpty()) event("DJBridge", reason)
        if (interrupted) message("操作结果未知，请重新连接后核对。")
        if (old?.engine?.exporting == true) message("未能导出 ESP32 日志。")
        if (again) {
            lostCount++
            connect(Nearby(address, requireNotNull(paired), 0, true), true)
        } else {
            context.stopService(service)
            if (reason.isNotEmpty()) manual = true
        }
    }
}

class ConnectionService : Service() {
    override fun onBind(intent: Intent?) = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(
            NotificationChannel("connection", "设备连接", NotificationManager.IMPORTANCE_LOW)
        )
        val open =
            PendingIntent.getActivity(
                this,
                0,
                Intent(this, MainActivity::class.java),
                PendingIntent.FLAG_IMMUTABLE,
            )
        val notification =
            Notification.Builder(this, "connection")
                .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
                .setContentTitle("DJBridge")
                .setContentText("正在保持蓝牙连接")
                .setOngoing(true)
                .setContentIntent(open)
                .build()
        startForeground(11, notification)
        if ((application as DJApp).bridge.session == null) stopSelf()
        return START_NOT_STICKY
    }
}

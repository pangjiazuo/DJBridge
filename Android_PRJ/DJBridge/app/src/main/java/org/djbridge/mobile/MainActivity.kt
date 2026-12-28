package org.djbridge.mobile

import android.Manifest.permission.*
import android.app.PendingIntent
import android.content.*
import android.content.pm.PackageManager
import android.hardware.usb.*
import android.os.*
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.*
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.*

class MainActivity : ComponentActivity() {
    private val bridge
        get() = (application as DJApp).bridge

    private val bluetooth
        get() =
            if (Build.VERSION.SDK_INT >= 31) arrayOf(BLUETOOTH_SCAN, BLUETOOTH_CONNECT)
            else arrayOf(ACCESS_FINE_LOCATION)

    private fun allowed() =
        bluetooth.all { checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }

    private val permissions =
        registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
            if (allowed()) {
                bridge.active()
                if (!bridge.scanning && bridge.session == null) bridge.search()
            } else
                bridge.notice =
                    if (Build.VERSION.SDK_INT >= 31) "请允许“附近的设备”权限以搜索 DJBridge。"
                    else "Android 10 和 11 搜索蓝牙设备需要定位权限。"
        }

    fun search() {
        if (allowed()) bridge.search() else permissions.launch(bluetooth)
    }

    private val notifyPermission =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) {}
    private val usbAction
        get() = "$packageName.USB_PERMISSION"

    private val usb
        get() = getSystemService(UsbManager::class.java)

    private val grant =
        object : BroadcastReceiver() {
            override fun onReceive(context: Context, intent: Intent) {
                if (intent.action != usbAction) return
                val device = UsbPairing.find(usb)
                if (!awaitingUsb) return
                awaitingUsb = false
                if (device != null && usb.hasPermission(device)) bindDevice(device)
                else bridge.message("未获得 USB 授权。")
            }
        }
    private var awaitingUsb = false
    var enrolling by mutableStateOf(false)

    fun bindBoard() {
        if (bridge.session != null || enrolling) return
        bridge.endScan()
        val device =
            UsbPairing.find(usb)
                ?: return bridge.message("请使用支持数据传输的 USB 线连接一块 ESP32-C3，确认手机已开启 OTG。")
        if (usb.hasPermission(device)) bindDevice(device)
        else {
            awaitingUsb = true
            runCatching {
                    usb.requestPermission(
                        device,
                        PendingIntent.getBroadcast(
                            this,
                            2,
                            Intent(usbAction).setPackage(packageName),
                            PendingIntent.FLAG_IMMUTABLE,
                        ),
                    )
                }
                .onFailure {
                    awaitingUsb = false
                    bridge.message("无法请求 USB 访问权限。")
                }
        }
    }

    private fun bindDevice(device: UsbDevice) {
        if (bridge.session != null || enrolling) return
        enrolling = true
        lifecycleScope.launch {
            try {
                val name =
                    withContext(Dispatchers.IO) { UsbPairing.bind(usb, device, bridge.identity) }
                bridge.paired = name
                bridge.message("已绑定 $name，请保持电源供电并搜索 DJBridge。")
                bridge.event("DJBridge", "手机绑定完成")
            } catch (e: UsbPairing.Issue) {
                bridge.message(e.detail)
            } catch (_: Exception) {
                bridge.message("绑定未完成，请检查 USB 连接、固件和手机解锁状态。")
            } finally {
                enrolling = false
            }
        }
    }

    fun share(content: String, board: Boolean = false) {
        try {
            val folder = cacheDir.resolve("exports").apply { mkdirs() }
            val file =
                folder.resolve(
                    "DJBridge-${if (board) "ESP32-" else ""}${System.currentTimeMillis()}.txt"
                )
            file.writeText(content)
            val uri = FileProvider.getUriForFile(this, "$packageName.export", file)
            val intent =
                Intent(Intent.ACTION_SEND)
                    .setType("text/plain")
                    .putExtra(Intent.EXTRA_STREAM, uri)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            intent.clipData = ClipData.newUri(contentResolver, file.name, uri)
            startActivity(Intent.createChooser(intent, "导出日志"))
        } catch (_: Exception) {
            bridge.message("导出失败。")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        ContextCompat.registerReceiver(
            this,
            grant,
            IntentFilter(usbAction),
            ContextCompat.RECEIVER_NOT_EXPORTED,
        )
        if (
            BuildConfig.DEBUG &&
                Build.MODEL.contains("sdk", true) &&
                intent.getBooleanExtra("preview", false) &&
                bridge.session == null
        )
            showPreview(bridge)
        setContent {
            Dashboard(this, bridge)
            val data = bridge.boardLog
            LaunchedEffect(data) {
                if (data != null) {
                    bridge.boardLog = null
                    share(data, true)
                }
            }
            LaunchedEffect(bridge.session?.connected) {
                if (
                    Build.VERSION.SDK_INT >= 33 &&
                        bridge.session?.connected == true &&
                        !bridge.preview &&
                        checkSelfPermission(POST_NOTIFICATIONS) !=
                            PackageManager.PERMISSION_GRANTED &&
                        !getPreferences(MODE_PRIVATE).getBoolean("asked", false)
                ) {
                    getPreferences(MODE_PRIVATE).edit().putBoolean("asked", true).apply()
                    notifyPermission.launch(POST_NOTIFICATIONS)
                }
            }
        }
        if (
            !allowed() &&
                !bridge.preview &&
                savedInstanceState == null &&
                !getPreferences(MODE_PRIVATE).getBoolean("started", false)
        ) {
            getPreferences(MODE_PRIVATE).edit().putBoolean("started", true).apply()
            permissions.launch(bluetooth)
        }
    }

    override fun onStart() {
        super.onStart()
        if (allowed()) bridge.active() else if (!bridge.preview) bridge.notice = "搜索前请允许蓝牙访问。"
    }

    override fun onStop() {
        bridge.background()
        super.onStop()
    }

    override fun onDestroy() {
        unregisterReceiver(grant)
        super.onDestroy()
    }
}

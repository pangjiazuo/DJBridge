@file:Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")

package org.djbridge.mobile

import android.Manifest
import android.bluetooth.le.ScanFilter
import android.companion.*
import android.content.*
import android.content.pm.PackageManager
import android.os.*
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.RequiresApi
import androidx.compose.runtime.*

/** The OS association is optional and independent of the authenticated USB enrollment. */
@RequiresApi(31)
class PresenceService : CompanionDeviceService() {
    override fun onDeviceAppeared(address: String) {
        if (
            checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) !=
                PackageManager.PERMISSION_GRANTED
        )
            return
        Handler(mainLooper).post { (application as DJApp).bridge.wake(address) }
    }

    override fun onDeviceDisappeared(address: String) {}
}

@Suppress("DEPRECATION")
fun observeBoard(context: Context, address: String?, active: Boolean): Boolean {
    if (Build.VERSION.SDK_INT < 31 || address == null) return false
    return runCatching {
            val manager =
                context.getSystemService(CompanionDeviceManager::class.java) ?: return false
            if (manager.associations.none { it.equals(address, true) }) return false
            if (active) manager.startObservingDevicePresence(address)
            else manager.stopObservingDevicePresence(address)
            true
        }
        .getOrDefault(false)
}

@Composable
fun Accessory(b: Bridge) {
    val ctx = b.context
    if (
        Build.VERSION.SDK_INT < 31 ||
            !ctx.packageManager.hasSystemFeature(PackageManager.FEATURE_COMPANION_DEVICE_SETUP)
    )
        return
    val manager = ctx.getSystemService(CompanionDeviceManager::class.java) ?: return
    val address = remember(b.session?.connected, b.paired) { b.read("address") }
    var confirm by remember { mutableStateOf(false) }
    var waiting by remember { mutableStateOf(false) }
    var registered by
        remember(address) {
            mutableStateOf(
                address != null &&
                    runCatching { manager.associations.any { it.equals(address, true) } }
                        .getOrDefault(false)
            )
        }
    fun finish() {
        if (!waiting) return
        waiting = false
        registered =
            address != null &&
                runCatching { manager.associations.any { it.equals(address, true) } }
                    .getOrDefault(false)
        if (!registered) b.message("未添加配件，请在 DJBridge 附近重试。")
        else if (b.autoConnect && !observeBoard(ctx, address, true)) b.message("已关联配件，但系统未允许后台发现。")
        if (b.autoConnect && b.session == null) b.search(true)
    }
    val launcher =
        rememberLauncherForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) {
            finish()
        }
    DividerLine()
    if (registered) Label("系统配件", "已添加")
    else
        Action(
            "添加为系统配件",
            address != null &&
                !waiting &&
                !b.preview &&
                (b.session == null || b.session?.editable == true),
            busy = waiting,
        ) {
            confirm = true
        }
    if (confirm && address != null)
        Confirm(
            "添加为系统配件？",
            "将暂时断开手机蓝牙连接以便系统搜索。请在系统提示中确认这台 DJBridge。",
            "继续",
            dismiss = { confirm = false },
        ) {
            confirm = false
            waiting = true
            b.disconnect()
            val filter =
                BluetoothLeDeviceFilter.Builder()
                    .setScanFilter(ScanFilter.Builder().setDeviceAddress(address).build())
                    .build()
            val request =
                AssociationRequest.Builder().addDeviceFilter(filter).setSingleDevice(true).build()
            val cb =
                object : CompanionDeviceManager.Callback() {
                    override fun onDeviceFound(chooserLauncher: IntentSender) {
                        runCatching {
                                launcher.launch(
                                    IntentSenderRequest.Builder(chooserLauncher).build()
                                )
                            }
                            .onFailure { finish() }
                    }

                    override fun onFailure(error: CharSequence?) = finish()
                }
            runCatching { manager.associate(request, cb, Handler(Looper.getMainLooper())) }
                .onFailure { finish() }
        }
}

package org.djbridge.mobile

import android.hardware.usb.*
import android.os.SystemClock

/** USB Serial/JTAG (CDC) enrollment. There is intentionally no erase command here. */
object UsbPairing {
    fun find(manager: UsbManager) =
        manager.deviceList.values.singleOrNull { it.vendorId == 0x303a && it.productId == 0x1001 }

    class Issue(val detail: String) : Exception()

    fun bind(manager: UsbManager, device: UsbDevice, identity: Identity): String {
        require(device == find(manager) && manager.hasPermission(device))
        val data =
            (0 until device.interfaceCount).map(device::getInterface).first {
                it.interfaceClass == UsbConstants.USB_CLASS_CDC_DATA
            }
        val endpoints =
            (0 until data.endpointCount).map(data::getEndpoint).filter {
                it.type == UsbConstants.USB_ENDPOINT_XFER_BULK
            }
        val rx = endpoints.first { it.direction == UsbConstants.USB_DIR_IN }
        val tx = endpoints.first { it.direction == UsbConstants.USB_DIR_OUT }
        val usb = requireNotNull(manager.openDevice(device))
        try {
            check(usb.claimInterface(data, true))
            fun ask(command: String, prefix: String): String {
                val bytes = "$command\n".toByteArray()
                check(usb.bulkTransfer(tx, bytes, bytes.size, 2000) == bytes.size)
                val buffer = ByteArray(512)
                val line = StringBuilder()
                val deadline = SystemClock.elapsedRealtime() + 5000
                while (SystemClock.elapsedRealtime() < deadline) {
                    val n = usb.bulkTransfer(rx, buffer, buffer.size, 300)
                    for (i in 0 until n) {
                        val c = buffer[i].toInt().toChar()
                        if (c == '\n') {
                            val s = line.toString().trim()
                            line.clear()
                            if (s == "MINI REJECTED")
                                throw Issue("此 DJBridge 已绑定其他手机。换机清除旧绑定会同时删除板上的电源授权、规则和历史。")
                            if (s.startsWith("MINI $prefix")) return s.removePrefix("MINI ")
                        } else if (line.length < 512) line.append(c)
                    }
                }
                throw Issue("未收到 DJBridge 回应，请检查 USB 数据线和固件。")
            }
            val diag = ask("diag", "BRIDGE v")
            val name = diag.split(' ')[2]
            if ("phone=1" in diag) throw Issue("请先断开 DJBridge 的蓝牙连接。")
            val peer = ask("identity", "PUB ").removePrefix("PUB ").unhex()
            identity.validateBoard(name, peer)
            check(ask("bind " + identity.publicBytes().hex(), "BOUND") == "BOUND")
            identity.enroll(name, peer)
            return name
        } finally {
            usb.releaseInterface(data)
            usb.close()
        }
    }
}

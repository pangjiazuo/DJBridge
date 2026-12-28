@file:Suppress("DEPRECATION")

package org.djbridge.mobile

import android.annotation.SuppressLint
import android.bluetooth.*
import android.bluetooth.le.*
import android.content.Context
import android.os.*
import java.util.UUID

data class Nearby(val address: String, val name: String, val dbm: Int, val matched: Boolean)

@SuppressLint("MissingPermission")
class Ble(private val context: Context, private val owner: Bridge) {
    private val main = Handler(Looper.getMainLooper())

    private fun uuid(i: Int) = UUID.fromString("C3590211-3924-41FD-B8B1-7A421E08A00$i")

    private val service = uuid(1)
    private val cccd = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    private val adapter
        get() = context.getSystemService(BluetoothManager::class.java)?.adapter

    private var scanner: ScanCallback? = null
    private var gatt: BluetoothGatt? = null
    private var tx: BluetoothGattCharacteristic? = null
    private var channel: Channel? = null
    private var offer: PairOffer? = null
    private var lines = Lines()
    private var mtu = 23
    private var writing = false
    private val queue = ArrayDeque<ByteArray>()
    private val timeout = Runnable { owner.stop("连接超时，请靠近后重试。", true) }
    private val writeTimeout = Runnable { owner.stop("蓝牙发送超时，请重新连接。") }

    fun scan() {
        val radio = adapter?.bluetoothLeScanner ?: return owner.stop("请打开蓝牙。")
        val cb =
            object : ScanCallback() {
                override fun onScanFailed(errorCode: Int) {
                    if (scanner === this) owner.stop("蓝牙搜索失败，请稍后重试。")
                }

                override fun onScanResult(callbackType: Int, r: ScanResult) {
                    if (scanner !== this) return
                    try {
                        val label = r.scanRecord?.deviceName ?: r.device.name ?: "DJBridge"
                        val name = label.takeIf { it.matches(boardPattern) } ?: "DJBridge"
                        val match =
                            name.contains('-') &&
                                name.takeLast(5) == owner.identity.boardName?.takeLast(5)
                        owner.discovered(Nearby(r.device.address, name, r.rssi, match))
                    } catch (_: SecurityException) {
                        owner.stop("请允许蓝牙访问。")
                    }
                }
            }
        scanner = cb
        radio.startScan(
            listOf(ScanFilter.Builder().setServiceUuid(ParcelUuid(service)).build()),
            ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),
            cb,
        )
    }

    fun endScan() {
        scanner?.let { runCatching { adapter?.bluetoothLeScanner?.stopScan(it) } }
        scanner = null
    }

    fun connect(address: String, wait: Boolean) {
        endScan()
        val device = requireNotNull(adapter?.getRemoteDevice(address))
        gatt =
            requireNotNull(
                device.connectGatt(context, wait, callback, BluetoothDevice.TRANSPORT_LE)
            )
        if (!wait) main.postDelayed(timeout, 15000)
    }

    fun close() {
        endScan()
        main.removeCallbacks(timeout)
        main.removeCallbacks(writeTimeout)
        val old = gatt
        gatt = null
        tx = null
        channel = null
        offer = null
        lines = Lines()
        mtu = 23
        queue.clear()
        writing = false
        runCatching { old?.disconnect() }
        runCatching { old?.close() }
    }

    fun send(cmd: String) {
        try {
            val active = requireNotNull(channel)
            val bytes = if (offer != null) {
                check(cmd == "hello")
                PairOffer.request(owner.identity.publicBytes(), active)
            } else active.encode(cmd.toByteArray())
            require(bytes.size <= minOf(165, mtu - 3) && queue.size < 32)
            queue.addLast(bytes)
            pump()
        } catch (_: Exception) {
            owner.stop("蓝牙传输失败，请检查连接和传输长度。")
        }
    }

    private fun pump() {
        if (writing || queue.isEmpty()) return
        val g = requireNotNull(gatt)
        val write = requireNotNull(tx)
        val data = queue.removeFirst()
        writing = true
        if (Build.VERSION.SDK_INT >= 33) {
            check(
                g.writeCharacteristic(
                    write,
                    data,
                    BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT,
                ) == BluetoothStatusCodes.SUCCESS
            )
        } else {
            write.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
            write.value = data
            check(g.writeCharacteristic(write))
        }
        main.postDelayed(writeTimeout, 10000)
    }

    private fun runOnMain(g: BluetoothGatt, block: () -> Unit) {
        main.post {
            if (gatt !== g) return@post
            try {
                block()
            } catch (_: SecurityException) {
                owner.stop("请允许蓝牙访问。")
            } catch (_: Exception) {
                owner.stop("DJBridge 验证或蓝牙传输失败，请核对绑定后重试。")
            }
        }
    }

    private fun banner(
        g: BluetoothGatt,
        c: BluetoothGattCharacteristic,
        data: ByteArray,
        status: Int,
    ) =
        runOnMain(g) {
            if (c.uuid == uuid(4)) {
                check(owner.joining && channel == null && offer == null && status == 0)
                val candidate = PairOffer.parse(data)
                if (candidate.expired) {
                    owner.stop("绑定时间已过，请重新给小板通电，2 分钟内完成绑定。")
                    return@runOnMain
                }
                offer = candidate
                val banner = requireNotNull(g.getService(service)?.getCharacteristic(uuid(3)))
                check(g.readCharacteristic(banner))
                return@runOnMain
            }
            check(
                status == 0 &&
                    c.uuid == uuid(3) &&
                    channel == null &&
                    data.size == 20 &&
                    data.copyOfRange(0, 4).decodeToString() == "MB/2"
            )
            check(owner.joining == (offer != null))
            channel = owner.identity.channel(data.copyOfRange(4, 20), candidate = offer?.key)
            check(g.setCharacteristicNotification(c, true))
            val desc = requireNotNull(c.getDescriptor(cccd))
            val enable = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            if (Build.VERSION.SDK_INT >= 33)
                check(g.writeDescriptor(desc, enable) == BluetoothStatusCodes.SUCCESS)
            else {
                desc.value = enable
                check(g.writeDescriptor(desc))
            }
        }

    private fun incoming(g: BluetoothGatt, c: BluetoothGattCharacteristic, data: ByteArray) =
        runOnMain(g) {
            check(c.uuid == uuid(3))
            val decrypted = requireNotNull(channel).decode(data)
            for (line in lines.ingest(decrypted)) {
                if (gatt !== g) break
                val pending = offer
                if (pending != null) {
                    check(line == "PAIRED" && owner.joining)
                    owner.completeBinding(pending.key)
                    offer = null
                } else if (line == "PHONE RELEASED" && owner.releasing) {
                    owner.completeRelease()
                } else if (!owner.releasing) owner.session?.receive(line)
            }
        }

    private val callback =
        object : BluetoothGattCallback() {
            override fun onConnectionStateChange(g: BluetoothGatt, status: Int, state: Int) =
                runOnMain(g) {
                    if (status != 0 || state == BluetoothProfile.STATE_DISCONNECTED) {
                        owner.event("蓝牙", "连接断开，状态码 $status")
                        when {
                            owner.releasing -> owner.stop("未收到解绑确认，请重新连接后核对。")
                            offer?.claimed == true -> owner.stop("小板已绑定其他手机，请用原手机解除绑定。")
                            owner.joining -> owner.stop("绑定失败，请将手机靠近小板后重试。")
                            else -> owner.stop("DJBridge 已断开。", true)
                        }
                    } else if (state == BluetoothProfile.STATE_CONNECTED) {
                        main.removeCallbacks(timeout)
                        main.postDelayed(timeout, 15000)
                        check(g.requestMtu(247))
                    }
                }

            override fun onMtuChanged(g: BluetoothGatt, n: Int, status: Int) =
                runOnMain(g) {
                    if (status != 0 || n < 40) owner.stop("蓝牙传输长度不足。")
                    else {
                        val first = mtu == 23
                        mtu = n
                        if (first) check(g.discoverServices())
                    }
                }

            override fun onServicesDiscovered(g: BluetoothGatt, status: Int) =
                runOnMain(g) {
                    check(status == 0)
                    val s = requireNotNull(g.getService(service))
                    val w = requireNotNull(s.getCharacteristic(uuid(2)))
                    val r = requireNotNull(s.getCharacteristic(uuid(3)))
                    check(w.properties and BluetoothGattCharacteristic.PROPERTY_WRITE != 0)
                    check(r.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY != 0)
                    tx = w
                    val pairing = s.getCharacteristic(uuid(4))
                    owner.supportsPairing = pairing != null
                    when {
                        !owner.joining -> check(g.readCharacteristic(r))
                        pairing == null -> owner.stop("请先将 ESP32-C3 固件升级到 1.1 或更高版本。")
                        mtu < 109 -> owner.stop("当前蓝牙传输长度不足，请重连。")
                        else -> check(g.readCharacteristic(pairing))
                    }
                }

            @Deprecated("API < 33")
            override fun onCharacteristicRead(
                g: BluetoothGatt,
                c: BluetoothGattCharacteristic,
                status: Int,
            ) {
                if (Build.VERSION.SDK_INT < 33)
                    banner(g, c, c.value?.clone() ?: byteArrayOf(), status)
            }

            override fun onCharacteristicRead(
                g: BluetoothGatt,
                c: BluetoothGattCharacteristic,
                value: ByteArray,
                status: Int,
            ) = banner(g, c, value, status)

            override fun onDescriptorWrite(
                g: BluetoothGatt,
                d: BluetoothGattDescriptor,
                status: Int,
            ) =
                runOnMain(g) {
                    check(d.uuid == cccd && status == 0)
                    main.removeCallbacks(timeout)
                    owner.event("蓝牙", "已订阅通知")
                    owner.session?.start()
                }

            override fun onCharacteristicWrite(
                g: BluetoothGatt,
                c: BluetoothGattCharacteristic,
                status: Int,
            ) =
                runOnMain(g) {
                    check(status == 0 && c.uuid == uuid(2) && writing)
                    main.removeCallbacks(writeTimeout)
                    writing = false
                    pump()
                }

            @Deprecated("API < 33")
            override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
                if (Build.VERSION.SDK_INT < 33) incoming(g, c, c.value?.clone() ?: byteArrayOf())
            }

            override fun onCharacteristicChanged(
                g: BluetoothGatt,
                c: BluetoothGattCharacteristic,
                value: ByteArray,
            ) = incoming(g, c, value)
        }
}

package org.djbridge.mobile

import java.nio.ByteBuffer
import java.security.SecureRandom
import javax.crypto.Cipher
import javax.crypto.Mac
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/** PowerBridge/2. Each GATT write or notification carries exactly one authenticated record. */
class Channel(
    shared: ByteArray,
    challenge: ByteArray,
    private val random: ByteArray = ByteArray(16).also { SecureRandom().nextBytes(it) },
    private val phone: Boolean = true,
) {
    private val tx: SecretKeySpec
    private val rx: SecretKeySpec
    private var sent = 0L
    private var received = 0L

    init {
        require(shared.size == 32 && challenge.size == 16 && random.size == 16)
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(challenge + random, "HmacSHA256"))
        val prk = mac.doFinal(shared)
        mac.init(SecretKeySpec(prk, "HmacSHA256"))
        prk.fill(0)
        val info = "PowerBridge/2".toByteArray()
        val a = mac.doFinal(info + 1.toByte())
        val b = mac.doFinal(a + info + 2.toByte())
        tx = SecretKeySpec(if (phone) a else b, "AES")
        rx = SecretKeySpec(if (phone) b else a, "AES")
        a.fill(0)
        b.fill(0)
    }

    private fun record(mode: Int, key: SecretKeySpec, index: Long, data: ByteArray): ByteArray {
        require(index < 0xffffffffL)
        val iv = ByteBuffer.allocate(12).putLong(0).putInt(index.toInt()).array()
        return Cipher.getInstance("AES/GCM/NoPadding").run {
            init(mode, key, GCMParameterSpec(128, iv))
            doFinal(data)
        }
    }

    fun encode(data: ByteArray): ByteArray {
        require(data.isNotEmpty())
        val result = record(Cipher.ENCRYPT_MODE, tx, sent, data)
        return if (sent++ == 0L && phone) random + result else result
    }

    fun decode(data: ByteArray): ByteArray {
        require(data.size > 16)
        return record(Cipher.DECRYPT_MODE, rx, received, data).also { received++ }
    }
}

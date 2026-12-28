package org.djbridge.mobile

import android.content.Context
import android.os.Build
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.math.BigInteger
import java.security.*
import java.security.interfaces.ECPublicKey
import java.security.spec.*
import java.util.Base64
import javax.crypto.*
import javax.crypto.spec.GCMParameterSpec

class Identity(context: Context, scope: String = "") {
    private val store = context.getSharedPreferences(scope + "identity", Context.MODE_PRIVATE)
    private val vault by lazy { KeyStore.getInstance("AndroidKeyStore").apply { load(null) } }
    private val ec = scope + "bridge.agreement.v2"
    private val wrap = scope + "bridge.protection.v2"
    private val curve = ECGenParameterSpec("secp256r1")
    private val params by lazy {
        AlgorithmParameters.getInstance("EC").run {
            init(curve)
            getParameterSpec(ECParameterSpec::class.java)
        }
    }
    val boardName
        get() = store.getString("board", null)

    fun has(id: String) = store.contains(id)

    fun remove(id: String) = store.edit().remove(id).commit()

    private fun aes(): SecretKey {
        (vault.getKey(wrap, null) as? SecretKey)?.let {
            return it
        }
        return KeyGenerator.getInstance("AES", "AndroidKeyStore").run {
            init(
                KeyGenParameterSpec.Builder(
                        wrap,
                        KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT,
                    )
                    .setBlockModes("GCM")
                    .setEncryptionPaddings("NoPadding")
                    .setKeySize(256)
                    .build()
            )
            generateKey()
        }
    }

    private fun seal(id: String, value: ByteArray) =
        Cipher.getInstance("AES/GCM/NoPadding").run {
            init(Cipher.ENCRYPT_MODE, aes())
            updateAAD(id.toByteArray())
            Base64.getEncoder().encodeToString(iv + doFinal(value))
        }

    private fun open(id: String): ByteArray? {
        val data = Base64.getDecoder().decode(store.getString(id, null) ?: return null)
        return Cipher.getInstance("AES/GCM/NoPadding").run {
            init(Cipher.DECRYPT_MODE, aes(), GCMParameterSpec(128, data, 0, 12))
            updateAAD(id.toByteArray())
            doFinal(data, 12, data.size - 12)
        }
    }

    fun save(id: String, value: String) =
        store.edit().putString(id, seal(id, value.toByteArray())).commit()

    fun read(id: String) = open(id)?.decodeToString()

    // API 29/30 cannot use PURPOSE_AGREE_KEY. Keep their original wrapped identity across OS
    // upgrades.
    @Synchronized
    private fun pair(): KeyPair {
        if (has("private")) {
            val priv = requireNotNull(open("private"))
            try {
                val factory = KeyFactory.getInstance("EC")
                val pub = Base64.getDecoder().decode(store.getString("public", ""))
                return KeyPair(
                    factory.generatePublic(X509EncodedKeySpec(pub)),
                    factory.generatePrivate(PKCS8EncodedKeySpec(priv)),
                )
            } finally {
                priv.fill(0)
            }
        }
        if (Build.VERSION.SDK_INT >= 31) {
            val saved = vault.getKey(ec, null) as? PrivateKey
            if (saved != null) return KeyPair(vault.getCertificate(ec).publicKey, saved)
            check(boardName == null)
            return KeyPairGenerator.getInstance("EC", "AndroidKeyStore").run {
                initialize(
                    KeyGenParameterSpec.Builder(ec, KeyProperties.PURPOSE_AGREE_KEY)
                        .setAlgorithmParameterSpec(curve)
                        .build()
                )
                generateKeyPair()
            }
        }
        check(boardName == null)
        return KeyPairGenerator.getInstance("EC").run {
            initialize(curve)
            generateKeyPair().also { kp ->
                val key = kp.private.encoded
                try {
                    check(
                        store
                            .edit()
                            .putString("private", seal("private", key))
                            .putString(
                                "public",
                                Base64.getEncoder().encodeToString(kp.public.encoded),
                            )
                            .commit()
                    )
                } finally {
                    key.fill(0)
                }
            }
        }
    }

    private fun coord(n: BigInteger) =
        n.toByteArray().let { (ByteArray(32) + it).copyOfRange(it.size, it.size + 32) }

    fun publicBytes(): ByteArray {
        val point = (pair().public as ECPublicKey).w
        return byteArrayOf(4) + coord(point.affineX) + coord(point.affineY)
    }

    private fun agree(raw: ByteArray): ByteArray {
        require(raw.size == 65 && raw[0].toInt() == 4)
        val point =
            ECPoint(BigInteger(1, raw.copyOfRange(1, 33)), BigInteger(1, raw.copyOfRange(33, 65)))
        val peer = KeyFactory.getInstance("EC").generatePublic(ECPublicKeySpec(point, params))
        val kp = pair()
        require((kp.public as ECPublicKey).w != point)
        return KeyAgreement.getInstance("ECDH").run {
            init(kp.private)
            doPhase(peer, true)
            generateSecret()
        }
    }

    fun validateBoard(name: String, raw: ByteArray) {
        require(name.matches(boardPattern))
        agree(raw).fill(0)
    }

    fun enroll(name: String, raw: ByteArray) {
        validateBoard(name, raw)
        check(store.edit().putString("board", name).putString("peer", seal("peer", raw)).commit())
    }

    // Keep the phone key so the same owner can recover after an interrupted bind.
    fun clearBoard(): Boolean {
        val edit = store.edit()
        store.all.keys.filterNot { it == "private" || it == "public" }.forEach { edit.remove(it) }
        return edit.commit()
    }

    fun channel(
        challenge: ByteArray,
        random: ByteArray = ByteArray(16).also { SecureRandom().nextBytes(it) },
        phone: Boolean = true,
        candidate: ByteArray? = null,
    ): Channel {
        val secret = agree(candidate ?: requireNotNull(open("peer")))
        return try {
            Channel(secret, challenge, random, phone)
        } finally {
            secret.fill(0)
        }
    }
}

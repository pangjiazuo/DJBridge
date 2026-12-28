package org.djbridge.mobile

import androidx.test.platform.app.InstrumentationRegistry
import java.security.KeyStore
import java.util.UUID
import org.junit.Assert.*
import org.junit.Test

class IdentityTest {
    @Test
    fun twoFreshIdentitiesCompleteHandshakeAfterRelaunch() {
        val app = InstrumentationRegistry.getInstrumentation().targetContext
        val prefix = UUID.randomUUID().toString()
        val phone = Identity(app, prefix + "phone")
        val peer = Identity(app, prefix + "peer")
        try {
            val a = phone.publicBytes()
            val b = peer.publicBytes()
            assertEquals(65, a.size)
            assertEquals(4, a[0].toInt())
            phone.enroll("DJBridge-1234", b)
            peer.enroll("DJBridge-4321", a)
            assertTrue(phone.save("sample", "test-only"))
            val opened = Identity(app, prefix + "phone")
            assertArrayEquals(a, opened.publicBytes())
            assertEquals("DJBridge-1234", opened.boardName)
            assertEquals("test-only", opened.read("sample"))
            val challenge = ByteArray(16) { it.toByte() }
            val client = opened.channel(challenge)
            val packet = client.encode("hello".toByteArray())
            assertEquals(37, packet.size)
            val server = peer.channel(challenge, packet.copyOf(16), false)
            assertEquals("hello", server.decode(packet.copyOfRange(16, 37)).decodeToString())
            assertEquals(
                "HELLO 5\n",
                client.decode(server.encode("HELLO 5\n".toByteArray())).decodeToString(),
            )
        } finally {
            val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
            listOf("phone", "peer").forEach { id ->
                app.deleteSharedPreferences(prefix + id + "identity")
                listOf("bridge.agreement.v2", "bridge.protection.v2").forEach { name ->
                    if (ks.containsAlias(prefix + id + name)) ks.deleteEntry(prefix + id + name)
                }
            }
        }
    }
}

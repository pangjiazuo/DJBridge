package org.djbridge.mobile

import org.junit.Assert.*
import org.junit.Test

class PairOfferTest {
    @Test fun offerStatesAndEnvelope() {
        val key = ByteArray(65) { 4 }
        fun offer(state: Int) = "DJ/1".toByteArray() + state.toByte() + key
        assertArrayEquals(key, PairOffer.parse(offer(0)).key)
        assertTrue(PairOffer.parse(offer(1)).claimed)
        assertTrue(PairOffer.parse(offer(2)).expired)
        for (bad in listOf(offer(3), offer(1).copyOf(69), ByteArray(70),
                offer(0).apply { this[5] = 1 })) {
            assertThrows(IllegalArgumentException::class.java) { PairOffer.parse(bad) }
        }
        val shared = ByteArray(32) { 7 }
        val challenge = ByteArray(16) { 6 }
        val phone = Channel(shared.clone(), challenge)
        val data = PairOffer.request(key, phone)
        assertEquals(106, data.size)
        assertArrayEquals("JOIN".toByteArray()+key, data.copyOfRange(0,69))
        val board = Channel(shared.clone(), challenge, data.copyOfRange(69,85), false)
        assertEquals("pair1", board.decode(data.copyOfRange(85,106)).decodeToString())
        assertEquals("PAIRED", phone.decode(board.encode("PAIRED".toByteArray())).decodeToString())
        assertEquals("scan", board.decode(phone.encode("scan".toByteArray())).decodeToString())
    }
}

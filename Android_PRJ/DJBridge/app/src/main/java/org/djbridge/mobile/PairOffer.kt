package org.djbridge.mobile

/** The offer is provisional. Store it only after the encrypted PAIRED response. */
class PairOffer private constructor(val key: ByteArray, val claimed: Boolean, val expired: Boolean) {
    companion object {
        fun parse(value: ByteArray): PairOffer {
            require(value.size == 70 && value.copyOfRange(0, 4).decodeToString() == "DJ/1")
            val state = value[4].toInt()
            require(state in 0..2 && value[5].toInt() == 4)
            return PairOffer(value.copyOfRange(5, 70), state == 1, state == 2)
        }

        fun request(publicKey: ByteArray, channel: Channel): ByteArray {
            require(publicKey.size == 65 && publicKey[0].toInt() == 4)
            val proof = channel.encode("pair1".toByteArray())
            check(proof.size == 37)
            return "JOIN".toByteArray() + publicKey + proof
        }
    }
}

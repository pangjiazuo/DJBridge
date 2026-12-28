package org.djbridge.mobile

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class ProtocolTest {
    @Test
    fun cryptoKitInterop() {
        // Generated with the reference Channel.swift using a throwaway P-256 key pair.
        val channel =
            Channel(
                "21698DDD1B7DD5556429BDF16A293265F409E587D1F694B843FE20A3BEAD565F".unhex(),
                ByteArray(16) { 50 },
                ByteArray(16) { 60 },
            )
        assertEquals(
            "3C3C3C3C3C3C3C3C3C3C3C3C3C3C3C3CFE9AD73A54E9A78AF12997FE3D08DD243ADE753C17",
            channel.encode("hello".toByteArray()).hex(),
        )
        assertEquals(
            "83D805C151F71E48C7AAE5A75FF25E0B3E87B83D",
            channel.encode("scan".toByteArray()).hex(),
        )
        val packet = "C3BA2A3FC1622DC6130503868CFAAD6DB1A318C9C1F5B68E".unhex()
        assertEquals("HELLO 5\n", channel.decode(packet).decodeToString())
        assertTrue(runCatching { channel.decode(packet) }.isFailure)
    }

    @Test
    fun linesAndCapabilities() {
        val lines = Lines()
        assertTrue(lines.ingest("HEL".toByteArray()).isEmpty())
        val parts =
            lines.ingest(
                "LO\nUSB-C seq=0 state=OFF control=YES\nCAPS rule11=1 rule21=1 usb=1 controllable=1\nREA"
                    .toByteArray()
            )
        assertEquals("HELLO", parts.first())
        assertEquals("READY", lines.ingest("DY\n".toByteArray()).single())
        val t = Snapshot()
        t.accept(parts[1])
        t.accept(parts[2])
        assertTrue(t.complete)
        assertEquals("confirm C 0 on", t.rows.first().command)
        assertEquals("CONFIRMED USB-C seq=0 state=ON", t.rows.first().expected)
        t.accept(parts[1])
        assertFalse(t.complete)
        val bad = Snapshot()
        bad.accept(parts[1])
        bad.accept(parts[2].replace("rule11=1", "rule11=0"))
        assertFalse(bad.complete)
        assertNull(Port.parse("GRID seq=1 state=ON control=YES")!!.command)
        assertNull(Port.parse("USB-C seq=0 state=UNKNOWN control=YES")!!.command)
        assertNull(Port.parse("USB-A seq=256 state=ON control=YES"))
        assertTrue(runCatching { lines.ingest(ByteArray(190) { 65 }) }.isFailure)
    }

    @Test
    fun binaryPlan() {
        assertEquals("0130018114007F0401", Plan.encode(listOf(Rule()), 48))
        assertEquals("0150018700007F8401", Plan.encode(listOf(Rule(7, 0, on = true)), 80))
        assertEquals(
            "0150028800007F84018900007F0401",
            Plan.encode(listOf(Rule(8, 0, on = true), Rule(9, 0)), 80),
        )
        for (bad in
            listOf(
                "0130018114007F0801",
                "0150018701007F8401",
                "0150018B00007F8900",
                "0150018700007F8901",
                "00",
                "",
            )) {
            assertNull(Plan.decode(bad))
        }
        assertFalse(Plan.valid(listOf(Rule(), Rule(on = true))))
        assertFalse(Plan.valid(List(7) { Rule(enabled = false) }))
        assertTrue(Plan.valid(listOf(Rule(0, 480, 1), Rule(0, 480, 2))))
    }

    @Test
    fun utf8NamesAndActions() {
        val r = Rule(10, 0, name = "家里")
        val light = Rule(11, 0, target = Target(9, 0), name = "灯", on = true)
        val list = listOf(r, light, Rule(12, 0, enabled = false), Rule(13, 0, name = "室内"))
        assertEquals("E5AEB6E9878C", Plan.names(list)[0])
        assertTrue(Plan.valid(list))
        assertEquals(list, Plan.restore(Plan.cache(list)))
        assertFalse(Plan.valid(listOf(r.copy(name = "网".repeat(11)))))
        assertFalse(Plan.valid(listOf(r.copy(name = ""))))
        assertNull(parseName("01"))
        assertNull(parseName("FFFF"))
        assertEquals("家里", Radio.parse("RADIO W -40 1 E5AEB6E9878C", "W")?.name)
        assertNull(Radio.parse("RADIO B -40 1 414243", "W"))
        assertEquals("关闭 照明灯", Fault.parse("FAULT 8 0 12 0 9 0 11 2 E781AF")?.rule?.action)
        assertNull(Fault.parse("FAULT 1 0 7 0 255 1 11 1"))
    }

    @Test
    fun optionsAndNetwork() {
        val lamp =
            Lamp.from(listOf(Option.parse("OPT 5 1 1 3")!!, Option.parse("OPT 6 42 10 100")!!))!!
        assertEquals(listOf(10, 55, 100), lamp.levels)
        assertEquals("1 kW 车充 · SDC 1", Option.parse("OPT 350010 1 1 2")?.attachment)
        assertEquals("车辆 → 电源", Option.parse("OPT 350011 2 1 3")?.label(2))
        assertNull(Option.parse("OPT 1 65 101 100"))
        assertNull(networkCommand("", "test-only"))
        assertNull(networkCommand("guest", "short"))
        assertTrue(networkCommand("s".repeat(32), "A".repeat(63))!!.length + 16 <= 165)
    }

    @Test
    fun logIntegrity() {
        val log = BoardLog(7, "1.0")
        log.receive("DLOG 7 BEGIN 96 5000000000")
        for (i in 1..96) assertNull(log.receive("DLOG 7 $i ${4294967296L+i} ${1+(i-1)%25} 1 2"))
        val text = log.receive("DLOG 7 END")!!
        assertTrue(listOf("96 条", "手机认证成功", "可用内存").all { it in text })
        for (bad in
            listOf(
                "7 END",
                "7 2 50 7 1 0",
                "7 1 500 7 0 0",
                "8 1 1 1 0 0",
                "7 1 1 1 raw 0",
                "7 1 2 128 0 0",
            )) {
            val test = BoardLog(7, "1.0")
            test.receive("DLOG 7 BEGIN 1 100")
            assertTrue(runCatching { test.receive("DLOG $bad") }.isFailure)
        }
    }

    @Test
    fun regionalDeviceList() {
        val data =
            JSONObject(
                """{"data":{"cr_devices":[{"pair_info":{"pair_key":"invalid"}}],
            "dy_devices":[{"base_info":{"name":"Mini","sn":"AB-CD1234"},"pair_info":{"pair_key":"${"A".repeat(32)}"}}]}}"""
            )
        val d = AccountClient.devices(data).single()
        assertEquals("1234", d.suffix)
        assertEquals("Mini", d.label)
    }
}

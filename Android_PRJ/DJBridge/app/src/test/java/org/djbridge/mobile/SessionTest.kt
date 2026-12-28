package org.djbridge.mobile

import org.junit.Assert.*
import org.junit.Test

class SessionTest {
    class Board : Host {
        override var now = 100L
        override val autoSync = true
        override val alertFailures = true
        val commands = mutableListOf<String>()
        val storage = mutableMapOf<String, String>()
        var notice = ""
        var disconnected = false

        override fun send(command: String) {
            commands += command
        }

        override fun stop(reason: String, retry: Boolean) {
            disconnected = true
        }

        override fun event(area: String, text: String) {}

        override fun message(text: String) {
            notice = text
        }

        override fun read(key: String) = storage[key]

        override fun save(key: String, value: String?): Boolean {
            if (value == null) storage.remove(key) else storage[key] = value
            return true
        }

        override fun connected(station: String, model: String) {
            storage["model"] = model
        }

        override fun export(text: String) {}
    }

    private val h = Board()
    private val s = Session(h, "DJBridge-0001")
    private val addr = "02:00:00:00:00:01"

    private fun feed(vararg lines: String) = lines.forEach(s::receive)

    private fun table() =
        feed(
            "USB-C seq=1 state=OFF control=YES",
            "CAPS rule11=1 rule21=1 ports=1 controllable=1",
            "READY",
        )

    private fun online() {
        feed("ATTACHED5 $addr 98", "FEATURE 8", "FIRMWARE 1.0 LOG1", "RESUMED")
        table()
        assertEquals("plan", h.commands.last())
        feed("PLAN 013000", "OPT 5 1 1 3", "OPT 6 20 10 100", "CONFIG LIST", "READY")
        assertTrue(s.editable)
    }

    @Test
    fun discoveryAndAuthorization() {
        s.start()
        feed(
            "HELLO 5",
            "FEATURE 8",
            "FIRMWARE 1.0 LOG1",
            "FOUND $addr 98",
            "FOUND 02:00:00:00:00:02 91",
            "SCAN_DONE",
        )
        assertEquals(2, s.stations.size)
        assertEquals("scan", h.commands.last())
        s.link("02:00:00:00:00:02")
        assertEquals(Phase.LISTED, s.phase)
        s.link(addr)
        feed("SUBSCRIBED EMPTY")
        s.authorize("bad")
        assertEquals(Phase.KEY, s.phase)
        s.authorize("a".repeat(32))
        assertTrue(h.commands.last().startsWith("authsave "))
        feed("SAVED OK", "AUTH OK")
        assertTrue(s.saved)
        assertFalse(s.known)
        table()
        assertEquals("plan", h.commands.last())
        assertTrue(h.storage.keys.none { it.startsWith("auth.") })
    }

    @Test
    fun retriesAndNoRepeatedWrites() {
        feed("ATTACHED5 $addr 98", "FEATURE 8", "RESUMED")
        repeat(3) {
            feed("READY")
            h.now += 3000
            s.tick()
        }
        assertEquals(3, h.commands.count { it == "ports" })
        table()
        feed("PLAN 013000", "CONFIG LIST", "READY")
        val p = s.ports.single()
        s.toggle(p)
        s.toggle(p)
        assertEquals(1, h.commands.count { it == "confirm C 1 on" })
        feed("ACK OK", "UNCONFIRMED readback", "READY")
        assertEquals("ports", h.commands.last())
        assertTrue(s.result.contains("未确认"))
        table()
        assertFalse(s.ports.single().enabled!!)
        s.toggle(p)
        feed(p.expected, "READY")
        assertEquals("ports", h.commands.last())
        assertEquals("", s.result)
    }

    @Test
    fun namedRulesRequireReadback() {
        online()
        val list = listOf(Rule(11, 0, target = Target(9, 0), name = "灯", on = true))
        assertTrue(s.replace(list))
        assertEquals("wn 0 E781AF", h.commands[h.commands.lastIndex - 1])
        feed("WNAME 0 41", "PLAN ${Plan.encode(list)}")
        assertTrue(s.rules.isEmpty())
        assertTrue(s.replace(list))
        feed("WNAME 0 E781AF", "PLAN ${Plan.encode(list)}")
        assertEquals(list, s.rules)
        assertTrue(s.ruleStatus.contains("已保存"))
        assertFalse(s.replace(list + list))
    }

    @Test
    fun telemetryExpiryAndRadio() {
        online()
        feed(
            "LIVE soc=33.50% minutes=59 thermal=1 temp=2780",
            "LIVE input=7W output=9W",
            "ATT 5 1 3",
            "LIVE USB-C meter_seq=1 input=0W output=9W",
        )
        assertEquals("27.8 °C", s.telemetry.temperature)
        assertEquals(9, s.telemetry.meters["USB-C 1"]?.output)
        h.now += 16000
        s.tick()
        assertTrue(s.telemetry.accessories.isEmpty())
        assertNotNull(s.telemetry.soc)
        h.now += 10000
        s.tick()
        assertNull(s.telemetry.soc)
        assertNull(s.telemetry.watts)
        assertTrue(s.telemetry.meters.isEmpty())
        s.engine.scan("W")
        feed("RADIO W -63 0 42657461", "RADIO W -40 1 414243", "RADIO W DONE")
        assertEquals("ABC", s.engine.radios.first().name)
        assertFalse(s.engine.radios.last().join)
    }

    @Test
    fun historyAndOptions() {
        online()
        feed("FAULT 8 0 12 0 9 0 11 2 E781AF", "FAULTS 8 7")
        assertTrue(s.engine.alert.contains("照明灯"))
        s.engine.acknowledge()
        assertEquals("seen 8", h.commands.last())
        s.apply(s.telemetry.lamp!!.brightness, 55)
        assertEquals("cfg 6 55", h.commands.last())
        feed("CONFIG OK", "READY")
        assertEquals("details", h.commands.last())
        feed("OPT 5 2 1 3", "OPT 6 55 10 100", "CONFIG LIST", "READY")
        assertTrue(s.telemetry.lamp!!.on)
        s.forget()
        assertEquals("forget", h.commands.last())
        assertFalse(h.disconnected)
        feed("FORGOTTEN")
        assertTrue(h.disconnected)
    }
}

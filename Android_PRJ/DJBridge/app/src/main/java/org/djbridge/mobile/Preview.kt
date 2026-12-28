package org.djbridge.mobile

// Opt-in emulator fixture. No hardware sessions, network requests or persistent writes.
fun showPreview(b: Bridge) {
    b.preview = true
    b.paired = "DJBridge-0001"
    val host =
        object : Host by b {
            override fun read(key: String): String? = null

            override fun save(key: String, value: String?) = true

            override fun connected(station: String, model: String) {}

            private val names = mutableMapOf<Int, String>()

            override fun send(command: String) {
                val session = b.session ?: return
                val f = command.split(' ')
                when {
                    f[0] == "wn" -> names[f[1].toInt()] = f[2]
                    command.startsWith("plan ") -> {
                        names.forEach { (index, hex) -> session.receive("WNAME $index $hex") }
                        names.clear()
                        session.receive("PLAN ${f[1]}")
                        session.ruleStatus = "模拟器预览，未写入设备。"
                    }
                    f[0] == "radio" -> {
                        val items =
                            if (f[1] == "B") listOf("Camp", "Trail Tag")
                            else listOf("Home 2.4G", "Studio", "Guest")
                        items.forEachIndexed { i, name ->
                            session.receive(
                                "RADIO ${f[1]} ${-41-i*16} 1 ${name.toByteArray().hex()}"
                            )
                        }
                        session.receive("RADIO ${f[1]} DONE")
                    }
                    f[0] == "time" && f.size == 3 -> session.receive("TIME 1 ${f[1]} ${f[2]}")
                }
            }
        }
    val s = Session(host, "DJBridge-0001")
    b.session = s
    val list =
        listOf(
            Rule(),
            Rule(7, 0, target = Target(4, 2), on = true),
            Rule(0, 1320, target = Target(3, 1)),
            Rule(11, 0, target = Target(9, 0), on = true, name = "Camp"),
            Rule(12, 0, target = Target(9, 0), name = "Camp"),
        )
    listOf(
            "ATTACHED5 02:00:00:00:00:01 98",
            "FEATURE 8",
            "FIRMWARE 1.0 LOG1",
            "TIME 1 ${System.currentTimeMillis()} ${zone()}",
            "RESUMED",
            "LIVE soc=78.00% minutes=116 direction=1 thermal=1 temp=2760 primary=1",
            "LIVE input=120W output=42W",
            "LIVE USB-C meter_seq=1 state=ON input=0W output=42W",
            "AC seq=1 state=OFF control=YES",
            "SDC seq=1 state=OFF control=NO",
            "USB-C seq=1 state=ON control=YES",
            "USB-C seq=2 state=OFF control=YES",
            "USB-A seq=1 state=OFF control=YES",
            "USB-A seq=2 state=ON control=YES",
            "CAPS rule11=1 rule21=1 ports=6 controllable=5",
            "READY",
            "WNAME 3 43616D70",
            "WNAME 4 43616D70",
            "PLAN ${Plan.encode(list)}",
            "INFO cycles=32 capacity=1008 firmware=01.00.0300",
            "OPT 1 90 50 100",
            "OPT 2 10 0 30",
            "OPT 7 500 500 1000",
            "OPT 5 1 1 3",
            "OPT 6 60 10 100",
            "OPT 8 1 1 2",
            "CONFIG LIST",
            "READY",
        )
        .forEach(s::receive)
}

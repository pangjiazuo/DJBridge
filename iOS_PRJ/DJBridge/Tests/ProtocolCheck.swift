import Foundation

@main enum ProtocolCheck {
  static func main() {
    var input = Lines()
    precondition(input.ingest(Data("HEL".utf8)) == [])
    let suffix =
      "LO\nUSB-C seq=0 state=OFF control=YES\nCAPS rule11=1 rule21=1 usb=1 controllable=1\nREA"
    let lines = input.ingest(Data(suffix.utf8))!
    precondition(lines.count == 3 && lines[0] == "HELLO")
    precondition(input.ingest(Data("DY\n".utf8)) == ["READY"])
    var snapshot = Snapshot()
    snapshot.append(lines[1])
    precondition(!snapshot.complete)
    snapshot.validate(lines[2])
    let port = snapshot.rows[0]
    precondition(snapshot.complete && port.command == "confirm C 0 on")
    precondition(port.expected == "CONFIRMED USB-C seq=0 state=ON")
    var lost = Snapshot()
    lost.validate(lines[2])
    precondition(!lost.complete)
    var invalid = Snapshot()
    invalid.append(lines[1])
    invalid.validate("CAPS rule11=0 rule21=1 usb=1 controllable=1")
    precondition(!invalid.complete)
    snapshot.append(lines[1])
    precondition(!snapshot.complete)
    precondition(Port("USB-A seq=1 state=ON control=YES")?.command == "confirm A 1 off")
    precondition(Port("USB-A seq=2 state=ON control=NO")?.command == nil)
    precondition(Port("USB-A seq=256 state=ON control=YES") == nil)
    precondition(Port("USB-C seq=0 state=UNKNOWN control=YES")?.command == nil)
    precondition(Port("AC seq=1 state=OFF control=YES")?.command == "confirm 2 1 on")
    precondition(input.ingest(Data(repeating: 95, count: 192)) == nil)
    precondition(!validCredential("short") && !validCredential(String(repeating: "z", count: 32)))
    precondition(validCredential(String(repeating: "A", count: 32)))
    print(
      "PASS: fragmentation, missing/duplicate/blocked ports, seq=0, SET syntax, readback expectations, credentials"
    )
  }
}

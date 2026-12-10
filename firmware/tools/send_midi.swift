// Send a short MIDI test pattern to the mGB cart over USB-MIDI (macOS, CoreMIDI).
//
//   swift firmware/tools/send_midi.swift            # play the test pattern to the first "mGB" destination
//   swift firmware/tools/send_midi.swift list       # list MIDI destinations
//   swift firmware/tools/send_midi.swift 90 3c 64   # send raw hex bytes
//   DEST=Arduinoboy swift firmware/tools/send_midi.swift   # pick another destination by name
//
// Pattern: note on/off for C4 E4 G4 C5 on channel 1, then CC7 = 100 and a pitch bend to centre.

import CoreMIDI
import Foundation

func destinations() -> [(MIDIEndpointRef, String)] {
    (0..<MIDIGetNumberOfDestinations()).map { i in
        let ep = MIDIGetDestination(i)
        var name: Unmanaged<CFString>?
        MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &name)
        return (ep, (name?.takeRetainedValue() as String?) ?? "?")
    }
}

let args = Array(CommandLine.arguments.dropFirst())
let dests = destinations()
if args.first == "list" {
    for (_, n) in dests { print(n) }
    exit(0)
}
let want = ProcessInfo.processInfo.environment["DEST"] ?? "mGB"
guard let (dest, destName) = dests.first(where: { $0.1.localizedCaseInsensitiveContains(want) }) else {
    print("no MIDI destination named \(want); found: \(dests.map { $0.1 })")
    exit(1)
}

var client = MIDIClientRef()
var port = MIDIPortRef()
MIDIClientCreate("mgb-send" as CFString, nil, nil, &client)
MIDIOutputPortCreate(client, "out" as CFString, &port)

func send(_ bytes: [UInt8]) {
    var list = MIDIPacketList()
    let pkt = MIDIPacketListInit(&list)
    _ = MIDIPacketListAdd(&list, MemoryLayout<MIDIPacketList>.size, pkt, 0, bytes.count, bytes)
    MIDISend(port, dest, &list)
    print(bytes.map { String(format: "%02x", $0) }.joined(separator: " "))
}

print("-> \(destName)")
if !args.isEmpty {
    send(args.compactMap { UInt8($0, radix: 16) })
} else {
    for note: UInt8 in [60, 64, 67, 72] {
        send([0x90, note, 100])
        usleep(250_000)
        send([0x80, note, 0])
        usleep(50_000)
    }
    send([0xB0, 7, 100])
    send([0xE0, 0x00, 0x40])
}
usleep(100_000)

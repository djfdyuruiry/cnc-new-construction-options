# Serial (Null-Modem) Multiplayer Restoration

Tiberian Dawn's serial "null-modem" multiplayer (two machines joined by a
serial cable or USB serial adapter) was restored on the
`feat/td_serial-nullmodem-restoration` branch. This page records what was
missing, where the replacement code came from, and what was changed to make
it work on modern platforms.

## What was missing

The serial transport was gutted long before NCO:

- `tiberiandawn/nullmgr.cpp`, `nullconn.cpp`, `noseqcon.cpp`, and
  `nulldlg.cpp` were removed (commit `883f98e`, "Removes most of Null modem
  code", 2020).
- The `NullModem` global, `PhoneBook`, and `SerialDefaults` were left behind
  inside `#if (0) // PG_TO_FIX` in `globals.cpp`.
- The game loop's serial paths in `queue.cpp` / `conquer.cpp` were stubbed
  out with `#if (0)` blocks, and `Select_Serial_Dialog()` /
  `Init_Null_Modem()` had declarations but no definitions.

## Source of the restored files

The replacement transport and dialogs were taken from the original 1995
Tiberian Dawn source, checked out locally at `~/src/cpp/CnC_Tiberian_Dawn`
(the Electronic Arts `CnC_Tiberian_Dawn` release, whose headers date to
1995). This follows the project's lineage: Remaster source -> Vanilla
Conquer Project -> NCO. The restored files (`NULLMGR.CPP`, `NULLCONN.CPP`,
`NOSEQCON.CPP`, `NULLDLG.CPP`) were cherry-picked onto current `main` from
the earlier PoC branch `feat/td_modem-serial-libserialport`, whose
skirmish-dialog refactor churn was discarded.

The wire protocol was preserved byte-for-byte: serial framing
(`PACKET_SERIAL_START 0xDABD`, length, CRC, terminator), the
non-sequenced ACK/retry queue in `noseqcon`, and the `SerialPacketType`
payload. Interoperability with the original TD95 builds on
little-endian platforms is therefore *possible* at the transport level,
but should not be relied on: NCO's unit/gameplay bug fixes and balance
changes mean the two builds would likely de-sync during play.

## Serial library

Serial access goes through a thin `common/serialport.h` /
`common/serialport.cpp` wrapper over **CSerialPort** (itas109), installed
via vcpkg as `cserialport` 4.3.3. It covers Windows, Linux, and macOS and
provides enumeration (`availablePortInfos()`), async reads, and DTR/RTS
control. The earlier PoC used `libserialport` instead; it was dropped
because it has no vcpkg port (the PoC linked it via distro `pkg-config`
on Linux only) and had no Windows/macOS backend.

The wrapper exposes a device-string API (`Open(device, baud, parity,
wordlen, stopbits, flowcontrol)`), so `NullModemClass::Init()` and
`Detect_Port()` no longer map DOS I/O addresses (`0x3f8`, `0x2f8`, ...)
to `COMn` names or consult the Windows modem registry. Devices are
enumerated names such as `COM2` or `/dev/ttyUSB0`.

## Fixes needed to make it work

- **32-bit sequence IDs:** `NonSequencedConnClass` redeclared
  `LastSeqID`/`LastReadID` as `unsigned long`, shadowing the base class's
  `unsigned int`. On 64-bit platforms `LastReadID + 1` never wrapped to
  `0`, so the first packet was never delivered. Both are now
  `unsigned int`.
- **Handshake restored:** `Test_Null_Modem` had a placeholder 2-minute
  busy-wait and its `SERIAL_CONNECT` seed/ID and wait phases commented
  out; all were restored (using `WinTickCount`).
- **Frame presentation:** the restored dialogs never called
  `Frame_Limiter()`, so under `NEW_VIDEO_BUILD` their redraws never
  presented (frozen screens). Added to `Test_Null_Modem`,
  `Com_Scenario_Dialog`, and `Com_Show_Scenario_Dialog`.
- **Joiner transmit:** the joiner's `GAME_OPTIONS` / timing-packet
  transmit blocks were commented out, so the host never saw the joiner
  ("Only one player"). Restored.
- **Game loop:** the serial branch in `Queue_AI_Multiplayer` and the
  serial chat-send path in `conquer.cpp` were re-enabled, removing the
  uninitialized `net` crash on the first game frame.

## Scope

Null-modem (direct cable/USB-serial) only. The AT-command modem paths
(`Dial_Modem`, `Answer_Modem`, phonebook, init strings) are still present
but unported and unsafe (e.g. `Phone_Dialog` segfaults on an empty
phonebook). They are greyed out behind a `SERIAL_MODEM_ENABLED` define
(default off) in the Dial/Answer buttons and modem-only settings controls.
`SerialSettingsType` still carries the modem-only fields until the modem
code itself is deleted, at which point the struct can be slimmed to
device/baud/flow control.

Rules comparisons between clients has not been implemented, so desync is possible if two instances disagree. Future work to compare hashes and block if not equal OR to allow copying hosts rules to client OR have a checkbox so hosts can set 'Default Rules' and/or a rules editor dialog for the game. Requires transmission of rules and/or signals to get clients to load default rules on scenario start. **Similar issues currently exist for network play**

## Testing

> A local virtual serial port can be opened on linux: `socat -d -d pty,raw,echo=0 pty,raw,echo=0` - read the output to see which PTY ports to use for the game test

- Linux <-> Linux: two instances bridged by a `socat` PTY pair.
- Windows <-> Linux: the Windows 10 test VM exposes a QEMU 16550 UART as
  COM2 via a unix socket, bridged to a host PTY with `socat`. Both sides
  were verified playing (unit movement, chat, combat) at 19200 baud, 8N1.

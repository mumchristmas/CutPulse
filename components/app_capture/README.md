# WM-100 capture

Call capture_start once after Iris startup. Pass the shared credential snapshot, or NULL for USB-only tests. Initialization copies credentials into the RAM-only Wi-Fi driver. The caller clears its snapshot. All tasks and PSRAM allocations last until reset.

The network worker owns the socket and edge_t. It uses one outstanding read-only request to the configured IPv4 and port (default TCP port 30001) with 2 s socket timeouts, a 16 KiB response limit and reconnect keyframes. The successful receive time is measured from link startup. WME2 and WMT1 are append-only in RAM until their export buffers fill. Exhausting USB export RAM leaves the network poller, live map and independent WMJ1 writer running. State 0 is offline, 1 waiting for Wi-Fi, 2 waiting for machine, 3 receiving, 5 replay. Negative states report allocation, startup or capacity/time errors (-1/-2/-3).

The mic worker uses the first of two ES8311 slots at 16 kHz and +30 dB. Manual batch recording, audio-page preview or an explicit eight-second test starts analysis. A fresh recording interval loses its first five 100 ms blocks for settling. Two hot blocks start a clip with up to 20 preceding blocks. Later triggers extend the 30-block tail. Only the latest event is retained, capped at 60 s. Export only after capture settles. Raw audio stays in RAM. The NAND job writer receives the synchronized spectrum and level only. No automatic formatting.

USB Iris RPC service 100 exposes methods 1 (mic test), 2 (timing), 3 (80 rows of six little-endian int16 values for left/right RMS ×10 dBFS, left/right absolute peak, left mean and left clipping count), 4 (status, replay and reads). tests/board.py implements the latter. Replay accepts test frames only while Wi-Fi is unconfigured. Reset to discard test data. Treat the local USB connection as trusted.

The UI reader uses capture_snapshot from a task. The poll worker accumulates six maxima every 500 ms and publishes the latest values under a short critical section. No history enters the WME format from the UI. The optional eight-second microphone diagnostic is available through Iris service 100 method 4 with a single byte 0x0A. Pause preview first or leave Sound. The reply echoes 0x0A on acceptance. A busy preview, motion, recording, save or another diagnostic rejects the request. Manual recording takes priority. Poll method 2 for 80 blocks, then use method 3 for the 960-byte statistics and method 4 opcode 5 for FFT readback. Unlike method 1, this diagnostic never triggers the event gate. No diagnostic starts from the touchscreen.

## Spectrum

The audio worker owns the FFT workspace and previous block. Each session primes with 1,600 mono samples, then analyzes the previous block + 448 samples of the next block using a 2,048-point Hann FFT. Each frame is timestamped at the previous block end minus 36 ms using the same elapsed clock as the machine. On transitions and discontinuities, reset the window. Manual capture outranks test and preview. Preview and the meter-only diagnostic do not change the PCM event buffer or WMB archive.

Only manual recording appends WMB1 peaks, one 104-byte record per occupied second, up to 1 MiB. The final partial record is published when a recording ends. No overwrite. Export after activity stops. RPC 100/4 opcode 5 accepts a session and first index as little-endian u32 and returns at most 8 records (<IIIHh96s for index, center_ms, fft_us, peak_hz, rms10 and bands). Opcode 6 reads up to 960 WMB bytes starting at a u32 offset. See tests/screen/device.py for the frozen test readback and tests/board.py for archive export.

The spatial map uses the current parsed WCS before position suppression. It does not change the WME2, WMT1, or WMB1 layouts. The FFT producer contributes only frames from a manual recording. A bounded matcher accepts at most 75 ms center skew, ignores round trips above 150 ms, and permits a closer frame to replace a provisional match. A separate PSRAM ring retains 16,384 points, their 96-band spectra and at most 32 contiguous program/tool/frame segments across the ring. Only compact geometry/metric values are copied to the UI, up to 32 at a time under the lock. Opening the offline example never feeds the recorder.


## Motion sources

NC samples use WCS and keep their program and operation. A running program
with a positive feed and a valid tool can plot at zero RPM. At standstill the
current block must also contain a motion axis outside comments. Rapid blocks,
known return and tool-change commands remain excluded.

Line-zero WM-100 probe cycles (T33 or the observed tool type 99) with positive
feed use MCS. With controller status 0 and no active program (line zero or
finished), a change between two consecutive MCS samples on the same tool
produces a manual point. Compare X/Y/Z in micrometres and A/C in thousandths
of a degree. Ignore B, work offset edits, the first poll and the first poll
after a gap or tool change. This detects motion, not the physical handwheel
or a probe contact. Manual movement forces a fresh position in the USB delta
and requests the adaptive boost for three seconds. Fixed rates stay fixed.
F0 and T0 stay zero. A rotating axis alone can give overlapping XYZ points.

## Archived jobs

During a manual recording the network thread passes each received observation to the history queue before live-map filtering. The audio worker supplies timestamped FFT frames. See [app_metrics](../app_metrics/README.md) for storage and timing. Iris service 100 method 4 accepts a one-byte read-only status request 0x07. The text response gives disk state, free space and the currently selected job and page. `frames` and `lost` count writes and queue overruns since boot. `saved` is the ID most recently closed in this boot and is zero immediately after restart. Use the job browser to inspect older jobs. The rec field uses idle (0), running (1), saving (2), saved (3), empty (4) and failed (5). batch is the file ID and accepted is the current batch frame count. The pre-start preview only updates the UI and adaptive polling. Each batch starts a fresh delta keyframe and live map.


## Connection settings

Only the network worker changes the current socket and persists settings. The nonblocking TCP handshake checks for a pending change every 100 ms with a two-second timeout. An established stream returns to blocking transfers with read and write timeouts. The screen submits a value copy through capture_configure. A pending save completes on the next snapshot after the worker returns from its current transaction. UI callbacks never perform network or flash I/O. The worker loads poll_v2 from namespace wm100 and falls back to the original 8-byte poll_v1 when absent. A verified binding stores the full serial plus settings atomically, with commit and readback. Application storage remains separate from Vibe Wi-Fi provisioning.

The base is a whole number from 1 through 20 Hz. Adaptive idle uses min(2, base) and changes use min(2 × base, 20). Existing startup, reconnect, line jump and state-change rules select the tier. Fixed mode always selects base. The target limits polling of machine telemetry only. Absolute microsecond deadlines carry fractional tick error forward. A delayed response resets the schedule without queuing extra requests. While moving or writing an archive only rate changes are allowed. Endpoint changes reset current heat and mapping data, retain the USB prefix and start a new keyframe.

Read-only Iris 100/4 opcode 0x09 reports IP, port, base, fixed flag, idle and boost targets and the save result. It accepts no settings payload. Run sh tests/check-settings.sh for host checks. For a local timing measurement run python3 tests/poll_fixture.py LAN_IP on a test computer, point the board at that computer on port 30002, then restore the original settings. The script listens for up to 180 s, with no link to any machine. The first connection simulates motion at seconds 7 through 16 using an empty program name and line zero. This exercises the polling tiers. Motion alone must not start recording. Later connections stay idle. Output gives connection number, seconds since the first request on that socket, and simulated motion flag.

## Discovery and load mapping

The station sends a 22-byte discovery request to its local IPv4 broadcast address on UDP 30000. Only an on-link source matching the advertised address is accepted. The source port can vary. The short reply window deduplicates candidates. A single candidate on an unconfigured device can be selected automatically. Reconnects compare the complete serial previously saved on a trusted LAN. Confirm candidate identity with GetMachineInfoReq and obtain a valid RealTimeDataRes before learning a new binding. Normal polling never performs periodic discovery. The Connection page can request an immediate search while idle. The read-only diagnostic 0x09 includes bound, searches, and seen, without exposing the serial.

The vendor supplies seven load positions. Read indices 0,1,2,3,4,6 and emit S,X,Y,Z,A,C. WME2 changes the load payload from seven signed 16-bit values to six. Changes to the unused position do not affect the delta mask. Position vectors remain unchanged. See sh tests/check-discovery.sh and the WMJ1 offsets in [app_metrics](../app_metrics/README.md).

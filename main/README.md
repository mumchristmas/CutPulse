# WM-100 device startup

Boot NVS and ESP-Iris recovery, then start app_capture using a temporary copy of shared Wi-Fi settings, clear it and start board_screen. Display, touch and mirroring use the existing BSP alignment policy. The GSP adapter receives read-only telemetry and live audio preview and application preference callbacks. The pointer/v1 USB test profile accepts bounded 480 × 480 display coordinates and routes captured 3D gestures to the same gesture handler as the touch panel. It forwards all other samples as GSP input. All display navigation runs through the same event handler. No TCP control listener is started.

The records service is initialized after capture and before the screen. The
Connection tab controls it through an explicit callback. Service 100 method 5
returns read-only UI initialization status, render errors, tick count and the
current LAN server state, never the code or token. The device defaults allocate
10 RPC slots for recovery (3), the collector (4), the pointer (1), diagnostics
(1) and one spare. Paint operations are dispatched by the GSP timer after
registration of the input handler.

# Pilot Utils 0.2.0

Prepared for Sony ILCE-6700 firmware 2.00, based on the public Utils 0.1.2 release and subsequent changes on Pilot main.

- Cleaned up English and Chinese menu labels; status banners stay ASCII for the camera font.
- Dust Curtain: expose the camera’s power-off shutter and silent-mode linkage controls.
- FTP: expose camera-native FTP settings and key assignment. Enabling the menu does not initiate a connection or transfer.
- Cine EI: expose Cine EI, request Log Off before disabling it, and refresh the LCD exposure readout on startup. Device confirmation is still needed for cold-start/readback, power-cycle, and LCD/EVF behavior.
- Flexible Exposure: independently select auto/manual aperture, shutter and ISO. This candidate also exposes their three toggle choices for ten video custom keys. It includes the worker wake-up fix so a switch takes effect promptly.
- Creative Look: refresh selected looks on startup, wake and menu changes; retain the upstream fix for titles colliding with the 4K60 menu. Keep Custom 5/6 based on ST. Existing Fn/menu integration is preserved.
- No new Pilot core required (public v0.2.2 ABI checked). Menu UI 0.5.0 supports the Utils settings page; use Menu UI 0.6.0 for native Fn assignment.

Three host-side suites pass: Flexible Exposure (including idempotence, rollback and the fallback option map), Creative Look refresh, and FL23 presets/gamma. These are simulated checks, not a camera test. On FW 2.00, verify assigning a custom key, using all three toggles, then disabling the module, and recheck Fn and Creative Look after sleep/wake before promoting this build. Native camera settings can persist across a reboot independently of the module's runtime changes.

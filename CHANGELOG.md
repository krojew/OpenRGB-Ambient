# [4.3.0]

* A screen edge can be remapped onto part of its LED range in standard mapping. Turning "Remap"
  on adds a second pair of sliders that pick the section the edge is spread across, and the LEDs
  of the range on either side of that section repeat the color at its ends. The section carries
  the same picture it would if it were the whole range, so remapping is a way to keep a strip
  lit end to end while the screen only reaches the part of it that faces the wall.

# [4.2.0]

* The number of frames per second sent to a device can be capped per device. Network fixtures
  accept a limited rate, and sending faster than they can take makes the light run behind the
  screen rather than look smoother, because the surplus waits in the fixture's receive queue.
* Devices reached over the network default to 30 FPS. Wired devices default to the capture rate,
  which sends every captured frame, as before.
* Brightness is set per device instead of globally, and now goes up to 200%. Above 100% the
  sampled color is brightened and clipped at full scale, so dim scenes still light the strip.
* Brightness configured before this version is carried over to the devices that were in use at
  the time, and only when it was switched on.

# [4.1.1]

* A LED range set back to front, with the second slider left of the first, now drives that part of
  the strip in the opposite direction, for a strip mounted against the direction the screen is
  sampled in. Zone mapping already offered this; standard mapping ignored the order.
* A device whose LED count changes while OpenRGB runs, for example after editing a device specific
  setting such as a segment count, is picked up right away instead of keeping the LEDs beyond the
  previous count dark until the next restart.

# [4.1.0]

* Settings are stored in OpenRGB profiles: saving a profile captures the ambient setup, and
  loading one applies it.
* The configuration moved to a JSON file in the OpenRGB plugin settings folder. Settings written
  by earlier versions are carried over on first start and the file they came from is kept as a
  backup.
* A device whose reported location changes case keeps its configuration instead of picking up a
  second set under the new spelling. Devices already carrying two entries are merged into one.
* Cool white LED compensation is now set per device instead of globally.
* Correct colors on HDR displays, unaffected by the Windows SDR content brightness setting.
* Only the sampled screen edges are read back from the GPU, lowering capture cost.
* Turning HDR on or off is picked up without restarting OpenRGB.
* Fixed a per-frame resource leak in screen capture.
* Fixed colors wrapping to dark when color correction pushed a channel past full scale.
* Fixed brightness compounding frame over frame, leaving the LEDs far darker than the setting,
  when smooth transitions were on.
* Cool white compensation configured before this version is carried over to the per device setting.
* Smooth transitions now reach their target color instead of settling short of it, which left
  the LEDs dim and, at low weights, kept dark colors from lighting at all.

# [4.0.3]

* OpenRGB 1.1 compatibility.

# [4.0.2]

* Fixed reversed zone parts mirroring colors with smooth transitions.

# [4.0.1]

* Fix not shutting down in some situations. 

# [4.0.0]

* OpenRGB 1.0 support.
* Plugin metadata and API version generated from the build configuration.

# [3.1.0]

* LED preview widget showing the captured frame with LED strips on all four edges.
* Per-zone enable/disable, with unmapped and disabled zones left untouched.
* Separate Standard and Zones configuration workflows.
* Master brightness slider.
* Saturation and wall color compensation strength options.
* Cached HDR to SDR conversion for zone strips.
* Fixed reversed horizontal and vertical dimensions in the LED preview.

# [3.0.3]

* OpenRGB 1.0rc2 support.
* Configurable Qt version, defaulting to Qt5.
* Fixed image processing ignoring row pitch alignment.
* Fixed preview not reflecting selected colors.

# [3.0.2]

* Listing only devices with a Direct mode.
* Fixed crash when turning off LEDs after the resource manager is gone.

# [3.0.1]

* Turning off LEDs on plugin unload.
* Fixed device list staying empty until the device list changed.

# [3.0.0]

* OpenRGB 1.0rc1 support.

# [2.4.0]

* Compatibility with 0.9.

# [2.3.1]

* Fixed not starting capture on start with OpenRGB >= 8.0.

# [2.3.0]

* Support for transition smoothing.

# [2.2.0]

* Color temperature option.

# [2.1.0]

* Option to disable cool white compensation.

# [2.0.1]

* Fixed crash with incomplete initial configuration.

# [2.0.0]

* OpenRGB 0.7 support.

# [1.3.1]

* Giving more time to shut off LEDs.

# [1.3.0]

* Workaround for not turning off leds sometimes.

# [1.2.0]

* More focused sampling regions.
* Fixed last led not lighting up.

# [1.1.0]

* HDR support (simplified).

# [1.0.0]

* Initial release.

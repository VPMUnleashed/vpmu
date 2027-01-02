# Stern Spike 2

Stern's second SPIKE platform (2017 on: Aerosmith first, then Iron Maiden, Batman 66, Deadpool,
Jurassic Park, ...). The game runs as a dynamically linked ARMv7-A (Cortex-A9, i.MX6) Linux
program and talks to the playfield's node boards over a UART; the display is a 1360x768 LCD drawn
with OpenGL ES 2.0 on the board's Vivante GPU, with H.264 clips decoded by its VPU through
gstreamer 0.10, and sound goes out through ALSA (two SGTL5000 codecs: main and center).

**Status: runs in PinMAME.** Aerosmith LE 1.15.0 (set `aero_115h`) runs through libpinmame
(`pinmame64.dll`) at 60 frames per second: the LCD is PinMAME display 0, it takes coins, START
begins a game (the song select; the flipper buttons change the song), the flippers, pops and
slings fire from their switches on the node boards, the trough kicks, the lamps, coils and sound
come out, and its NVRAM is kept across a restart. Not yet tried in VPX (there is no Aerosmith
table here yet); see "PinMAME" below. In the standalone harness (`spike2boot`) it starts through
Stern's own dynamic linker and libraries, formats its EEPROM store and NVRAM files, and brings up
its node boards: the four the title needs (CABINET, LOWER PLAYFIELD, PLAYFIELD, MINI PLAYFIELD)
pass its identification with the versions of the firmware images it holds, the optional ones
(cabinet lights, QR scanner, topper) are found missing. It then runs its driver test (every coil
pulsed once), resets its drop target and toy box, polls every board's switches and runs the
attract-mode lamp show - and takes coins. The LCD is drawn (OpenGL ES through ANGLE on the host)
and the video clips play: the boot screen, the attract score over its clip, the menus all come out
right. At about 3-6x real time with the LCD drawn. From a blank machine: Stern's **Guided Setup**
first (the service buttons work with the coin door open; MINUS from Language wraps to Save &
Exit, SELECT saves), then the attract loop, and with a credit ($1.00: four quarters) START begins a
game - "BALL 1", the song select, the trough kicks the first ball. Nothing moves the ball outside
a table (no playfield model - in VPX the table does that), so the game keeps re-serving it.

## How it works

The same model as Spike 1 (`src/spike1/README.md`): no board below the game program - Linux is
emulated at the system-call level.

- `spike2_cpu.*` - the CPU: **dynarmic** (A32 frontend, `arch_version` v7: Thumb-2, VFPv3, NEON),
  a 0BSD-licensed recompiler, because MAME's ARM cores stop at ARMv5/v6. Guest memory comes through
  dynarmic's page table; SVC goes to the host; CP15's TPIDRURO is a word the thread switch sets.
  Coprocessor accesses dynarmic cannot fault (OpenSSL's start-up probes) read 0 and are logged once.
  Nothing else sees dynarmic.
- `spike2_memory.*` - one 4 GB host reservation for the guest's address space, committed page by
  page as the guest maps; the kernel's layout (stack below 0xbf000000, mmap top-down from
  0xb6000000, brk up from the program, the 0xffff0000 helper page). Mappings go below 0x40000000
  only when the space above is full, down to 32 MB above the brk heap, which grows until it meets
  one (Deadpool maps over 1.8 GB). A read-only file mapping of 1 MB or more is lazy, as the
  kernel's is: its pages are in no page table until touched, and the first touch - the CPU's,
  through dynarmic's fault path, or the host's, through `host()` - copies that page of the file in.
  Deadpool maps its 1.6 GB `image.bin` at start-up and reads one page of each asset's header (73 MB
  in all); copied whole, the mapping read 1.6 GB from disk before the game drew anything.
- `spike2_linux.*` - derived from `spike1_linux.cpp` (scheduler, futexes, signals, files, NVRAM),
  plus what a dynamically linked program needs: the program's PT_INTERP (Stern's `ld-linux.so.3`)
  loaded beside it with ARMv7 auxv/hwcap, file-backed and fixed `mmap`, `mprotect`, translation
  cache invalidation on unmap/remap/cacheflush, POSIX timers with glibc's SIGEV_THREAD helper
  (`rt_sigtimedwait`, siginfo per pending signal), thread names (`/proc/self/task/<tid>/comm`).
  A `sched_yield` with no other thread ready sleeps to the next wake-up instead of spinning.
  `SPIKE2_FILES=1` (with `SPIKE2_LOG=1` under PinMAME) logs each of the machine's files the game
  opens or maps, with how much it has read of them so far. When the game stops, the log has what it
  wrote on its console in its last second ("the program's last words"), with or without
  `SPIKE2_LOG`: the dynamic linker (exit status 127) and the C library (an abort) say there why.
- `spike2_hle.*` - the libraries the host provides in place of the board's hardware libraries:
  libEGL, libGLESv2, gstreamer (+app, +video), ALSA, glib, gobject. For each, the host builds a
  small ARM shared library at start-up exporting exactly what the program imports (with symbol
  versions - ALSA's - so the dynamic linker accepts it). Each function is a stub that traps to its
  host function, which reads the arguments as AAPCS-VFP passes them - and can call back into the
  game (a stack of continuations per guest thread). A thread the host needs (gstreamer's
  streaming thread, the GLib main loop) is the game's own pthread, started through the program's
  PLT, running a worker routine in the stub library. The board's other libraries (glibc 2.21,
  libstdc++, OpenSSL 1.0, curl, gnutls, freetype, ...) run as they are.
- `spike2_hle_gl.cpp` - EGL and OpenGL ES 2.0 (+ the few ES 3.0 calls the game makes) drawn by
  **ANGLE** (OpenGL ES on Direct3D 11), loaded at run time from a directory the host names: calls
  go through as they are, guest pointers become host pointers into the guest's block (client-side
  arrays work), the LCD's window surface is an off-screen surface read back when the host wants a
  frame - straight into the host's own buffer if it gives one of the LCD's size
  (`display.lcd_storage`, PinMAME's does) - and each guest thread keeps its own EGL binding.
  Vivante's direct textures (`glTexDirectVIV`, `glTexDirectVIVMap` - the decoder's I420 pictures)
  are converted to RGBA on `glTexDirectInvalidateVIV` (I420 and YV12 with SSE2 on x64, the same
  bytes as the plain code). S3TC textures (DXT1/3/5 - Deadpool's art) are decoded to RGBA on
  upload: Vivante's GPU takes them at any size, Direct3D only in whole 4x4 blocks, and ANGLE
  refuses the rest (they drew black). `eglSwapBuffers` waits for the next 60 Hz vblank.
  **A second display** (Star Wars' 480x272 playfield LCD: the board's `/dev/fb2`, Vivante display
  2): `fbGetDisplayByIndex` and `fbCreateWindow` give 0x1000 and 0x2000 + the index, a window's
  surface is its display's size, `FBIOGET_VSCREENINFO` on fb0 and fb2 answers each size, and the
  second's frames go to `on_second_frame`. Star Wars draws that picture into a direct texture in
  the LCD's context and maps the same memory onto a texture in the other's, so every context
  shares the first's textures and a texture mapped onto another's memory is that texture (a direct
  texture an FBO draws into is not uploaded over). It swaps both from one thread, each swap
  waiting, so it renders 30 frames a second and times its scenes by them (not waiting on the
  second ran its text and animations twice as fast). Frames are read back through four pixel
  buffers in turn, each behind a fence and flushed to the GPU as it is queued: a swap takes the
  newest the GPU has finished and never waits (with two, mapped a frame late, it waited whenever
  VPX kept the GPU busy - Rush's song videos ran the machine at ~90% of real time, its sound
  crackling). The flush matters: the host draws into no window, so nothing else sends a frame's
  commands before the next swap looks at its fence, which then found it not done (on an RTX
  under ANGLE only 32-49 of 57 pictures a second were taken; with the flush, all of them).
  **Stranger Things LE's projector** is that display too, the board's HDMI output, 848x480 (the size
  the game sets on `/dev/fb2`; `SPIKE2_INIT_PROJECTOR`, machine driver `spike2_projector`,
  `spike2_pinmame_set_mini()`): its scenes for the drive-in screen and the spots it throws around
  them. It also swaps both displays from one thread, so 28 LCD pictures a second is its full rate.
  A table can show it on flashers across its screen panels (display 1).
  **Venom's** (the Premium/LE's and the Pro's alike) is there too, 800x480 (the size its game sets
  on `/dev/fb2`; `SPIKE2_INIT_HDMI800`, the same machine driver): 30 ten-second particle loops of its
  own, one per colour (green in attract, orange in a game), with a symbiote drawn over them. Which
  part of the machine shows it is not in the program or Stern's readmes. The same 28 LCD pictures a
  second.
  **The screen in The Mandalorian's topper** (the Premium/LE's and the Pro's) is on that output as
  well, 1280x800, the largest (`SPIKE2_INIT_TOPPER`, machine driver `spike2_topper`). The player sees
  it in a pane of glass, so the game draws it mirrored; display 1 is turned back, as the player sees
  it. The LCD gets 30 pictures a second with the topper and without it.
  `SPIKE2_GLCHECK=1` logs the first GL error of each kind after uploads and draws. Without ANGLE,
  `spike2_hle_libs.cpp` is a null renderer.
- `spike2_hle_gst.cpp`, `spike2_video.*` - gstreamer 0.10 as the game uses it (filesrc ! qtdemux
  ! vpudec ! fakesink with handoffs, a bus watch, a GLib main loop): a pipeline is a clip
  (QuickTime/MP4 demuxed here, H.264 decoded by the system's own decoder, `spike2_h264.*`) and a clock; its streaming
  thread decodes each picture into a pooled GstBuffer and calls the handoff at the picture's time;
  state changes and EOS go to the bus watch, position/duration/seek/rate as the game asks. A clip
  is read where it lies in the set's mapping, as filesrc reads it: its index (the moov box) when it
  opens, each picture's bytes as it is decoded, and the set's own thread has the system read 8 MB
  ahead of the decoder (`spike2_set::read_ahead()`: PrefetchVirtualMemory, madvise), so the
  machine's thread does not wait on the disk. Before 2026-11-27 a clip was copied whole when it
  opened, on the machine's thread: a Led Zeppelin song's clip (80-400 MB) stopped the machine at the
  song's start - 6.5 s from the USB disk, 18 s while it was busy - flippers, slings and pops with it.
  Each clip decodes its next pictures ahead, up to two, on a thread of its own
  (`spike2_clip::set_ahead()`, after vpmu pull request 15), so the machine's thread does not
  stand still while the system's decoder works: of Metallica's time on that thread this was the largest
  part, too much for an older CPU (AMD FX-8300, vpmu issue 35). The game sees no difference: it gets the
  same pictures at the same emulated time on any PC, as `decode_next()` waits for a picture that is not
  ready - the first after a start or a seek always, as before. The thread starts when the clip plays, and
  ends when the game drops the clip; the machine does not wait for that (`gst_state::ending`), only its
  stop does, before the set's files go. `VPMU_VIDEO_AHEAD=<0-8>` sets how many pictures, 0 for no
  thread; a run that is recorded or played back has none. The log says once a minute how fast the game
  ran, how much of the time the machine's thread was at work and how much of it went to the clips.
- `spike2_h264.*` - the clips' H.264 pictures come from the operating system's own decoder, found
  when the first clip plays; none is compiled in or linked (OpenH264 was, until 2026-12-04). Windows:
  Media Foundation's H.264 decoder (msmpeg2vdec.dll, made with CoCreateInstance and fed by hand, in
  software), mfplat.dll's functions looked up at run time, so the library still loads where Media
  Foundation is missing. Linux: FFmpeg's libavcodec through dlopen (libavcodec.so.58 to .66, FFmpeg 4
  to 9): one the process has already (VPX standalone links its own, beside its program), else one
  beside the program, else the system's newest; its own `h264` decoder, else the `libopenh264`
  wrapper. macOS: the same, through VPX's own libavcodec (`libavcodec.<major>.dylib` in its bundle's
  `Contents/Frameworks`), else Homebrew's. Nothing of FFmpeg is needed to build: the few
  AVPacket/AVFrame fields used are read at their offsets, the packet's checked against `av_new_packet()` when the library opens, each
  frame's size and format checked as it comes. A Baseline clip (most; Batman 66's are High profile,
  and some of Godzilla's, Jurassic Park's and Deadpool's Main or High) is decoded with low delay,
  each picture out as it is decoded; a Main or High one holds its B pictures back until the stream's
  end. FFmpeg gives each picture its time; Media Foundation's own time on a picture is not to be
  trusted (a clip's first picture came out with its 39th's), so there each picture out takes the
  earliest time sent and not yet out (they come out in the order shown). The track of a clip with B
  pictures starts one to three pictures after 0, and its edit list says so: `spike2_clip` takes that
  off, as qtdemux does, so the clip starts and loops on time (until 2026-12-16 it was that much late:
  83 ms for most of Batman 66's clips, 67 ms for most of Elvira's House of Horrors'). Without a decoder -
  a Windows "N" edition without the Media Feature Pack, a Linux system with no libavcodec or one
  built without H.264 - the clips play on their clock without pictures and the game runs on; the
  log (PinMAME's, so VPX's too) says once which decoder it uses (`video: H.264 pictures from ...`)
  or why there is none (`video: no H.264 decoder, ...`).
- `spike2_hle_libs.cpp` - ALSA (`snd_pcm_writei` takes samples at the card's pace) and the null
  EGL/GLES. The mixer is the board's: the game's volume setting goes through its own curve to a
  0-127 value it scales to the "PCM" control's range on both cards (ctl `backbox` = card 0, the
  main codec; `cabinet` = card 1, the center one), which is the SGTL5000's DAC volume, 0-192 in
  half-dB steps, 192 = 0 dB; "Line Out Mute" at 0 silences a card. So the in-game volume sets the
  level PinMAME plays at, as the machine's DAC does: Deadpool's default (13) is about -26 dB, its
  highest setting full scale. The center card drives the cabinet speaker as a differential pair -
  its right channel is its left inverted (the spike2docs notes, measured on Godzilla; King Kong
  here: L/R correlation -1.000, |L+R| 0) - so the host mix adds its (L - R) / 2 to both sides of
  the main card's (until 2026-10-12 it added L and R, out of phase between the sides, and gone
  when summed to mono).
- `spike2_devices.*` - Spike 1's device model ported: the node bus on `/dev/ttymxc1` (Spike 1's
  framing; coils with reflexes, LEDs in both of Spike 1's forms, motors, steppers, switches), the
  CPU board's inputs on `/dev/spidev1.0`, `/dev/i2c-1` (the 24xx EEPROMs at 0x50/0x51, the RTC at
  0x68 and the AT24MAC's MAC address at 0x5b over SMBus, the codecs at 0x0a/0x2a as plain
  registers), `/dev/rtc`. What is Spike 2's own:
  - **Tables by structure.** The program is stripped, so the boards, the devices and the manual's
    switch, coil and LED numbers are found by what their `{entries, count, size}` tables hold
    (`find_tables()`): Aerosmith has 313 devices on 9 boards - 104 switches, 23 coils, 185 LED
    channels, all with the manual's numbers. Deadpool's SDK (2018) lays them out its own way: 48-byte
    device entries (its name as a string, then the name list, a description list, board/position at
    +28, type at +32) with the types numbered 1 switch, 2 coil, 3 LED (Aerosmith: 7, 2, 4), the coil
    table's device index and number in one word, and the CPU board's switches numbered from 1001;
    603 devices on 10 boards - 103 switches, 22 coils, 477 LED channels (its optional ETopper's from
    Light Reference 2000). Dungeons & Dragons (2025, system 2.7.0) is Deadpool's SDK as it is: 415
    devices on 11 boards - 103 switches, 20 coils, 291 LED channels - with a QR scanner board
    (node 4) the model answers like any other. Its cabinet switches go up to 104, so its CPU board's
    keep the game's own numbers, 1001-1024 (Aerosmith's and Deadpool's are 101-124: Aerosmith's SDK
    numbers them from 1, which a node's switches use too). Star Wars (2017, Deadpool's SDK, system
    2.7.0) sets a bit above its Lower Playfield board's bus address (0x408: node 8), so only the
    address's byte is the address.
  - **Board identity.** `GetVersion` has an eleventh byte, and a board whose version is not that of
    the firmware image the game holds for its kind and chip gets reflashed. The images are encrypted
    (Intel HEX with record types 06/07: a header, then page checksums), so the board reports what the
    game made of the image itself: its image record in guest memory, found by its key - the CRC-32 of
    the firmware family's name and the chip family (`node_identity()`). Aerosmith's pinnode boards
    report 1.19.0.1, its coil4node 1.19.0.4. The part ID a board reports is that of the chip its
    firmware file is built for (LPC1313 first).
  - **Absent boards.** The bridge answers a frame to a board that is not fitted at once, with
    status bit 2; the game's start-up probes every address 1-31.
  - **GetStatus** counts the frames a board took since the last GetStatus (the game compares).
  - **Factory provisioning.** The board's "factory config" (192 bytes at 0x40 in EEPROM 0x50,
    AES-192-OFB with a key derived from the board's MAC and unique-ID fuses) is written on the
    game's first read of a blank board, as Stern's factory would; the key constant and IV are
    found in the program by what its code does. The plaintext - zeros and a nonce that passes the
    game's CRC-32(SHA-1) check - is the Spike-Pi project's (`spike2_crypto.*`: SHA-256, AES-192).
  - **The AC line.** The power distribution board's line frequency and power-fail input reach the
    game as IIO files (`in_power_frequency` in hundredths of a hertz, `in_power_input`); without a
    60 Hz line the game stops some 16 s after start with "CHECK POWER DISTRIBUTION BOARD" (the
    Spike-Pi project found the files; `spike2_linux.cpp` provides them).
  - **Balls.** A full trough by default (Aerosmith: 6): the game will not start a game short of its
    "balls installed". Only the switches named `TROUGH <n>` count: Guardians' GROOT TROUGH 1-4 hold
    its locked balls and start empty (closed, it had ten balls, four of them locked at power-up).
  - **Power and the coin door interlock.** The interlock switch (CPU board input 23, closed with the
    door shut) carries the coils' 48 V: open, the game shows "48V DISABLED" and a coil the game
    still drives does not move (`coil_level()` reads 0). The node bus's own power is the game's to
    switch (bridge command 0x07 - off for 2 s at start-up; with the door open the title's "COIN DOOR
    OPEN NODEBUS POWER" adjustment decides): off, no board answers and their outputs go dark; back
    on, they start over. The bridge's state (0x0a) reports that power in bit 0 and, in bit 1, that it
    holds its settings - clear, the game sends them all again (0x07, 0x08, 0x0b, 0x09), which it
    did every half second while the model answered bit 1 clear.
  - Serial reads time out as termios' VMIN/VTIME say. An SPI message to the CPU board takes the
    time its bits need at the clock the game sets, plus 20 µs: Deadpool polls those inputs in a
    loop that nothing else paces (3.8 million transfers in 2 s, at 0.18x real time, before).
  - **Coil reflexes** (0x41, what fires the flippers, pops and slings on the board itself): 47
    bytes on Spike 2 where Spike 1 sends 32 - seven u16 times instead of five, so the switch bytes
    start at 21, not 17 (triggers at 23, 24 and 25, end-of-stroke at 26). Aerosmith arms its three
    flippers (full power for 40 ms, then 30/255 while held), three pops and two slings at a game start.
    Any of the three triggers fires the coil - Spike 1's rule of node firmware 0.28-0.52 (34 bytes:
    "two bytes, then three at 19, the EOS at 22") two u16 times on, as here. Bond fires its two pops
    with one coil (23): its rule names both switches, `5c 5d` (69, 70), and before 2026-11-27, with
    byte 23 alone read, the right pop (70) fired nothing. No other rule seen uses 24 or 25 (every
    harness log here, 2026-11-27). Metallica Remastered's Loop Up Post (29) is the other: `48 49`,
    either loop's rollover (78, 79) raises the one post. Bytes 29 and 30 fire the coil too (the
    board's own code, pinnode 1.33.0 and 1.41.0 in the bench, 2026-12-18; 28, 31 and 32 do not): D&D
    1.11 arms its cube magnet at a game's start with the Right Loop (`42`) in byte 29 and nothing in
    23-25 - read before 2026-12-18 as no trigger at all, so that magnet never caught a ball.
    **The second power** (byte 4) runs for the second time (5-6) after the pulse, as the short `0x40`
    runs it - except a flipper's, which holds while its trigger stays active. The game marks a
    flipper's rule: its flipper code (D&D 1.11 at 0x4186e4) puts 5 in byte 44 with an EOS switch and in
    byte 46 without, where the code behind every other rule (0x5c9f40, the table-driven 0x2fdcc8)
    leaves 42-46 at 0; the builder (0x5c9cfc) takes them as its 8th and 10th arguments, byte 45 a time
    (5 ms: D&D sends 1, Avengers, Metallica and Rush 5). Every flipper rule in the harness logs has
    42-46 `00 00 05 05 00`, the post, magnet and diverter below all 0. A second power with no second
    time holds while active too (The Mandalorian's mini playfield flippers: 30, time 0, byte 44 0). The
    timed holds seen: Metallica's Loop Up Post, 170 for 32 ms then 68 for 750 ms (a rollover closes for
    a few ms: the post was up ~40 ms before 2026-11-27, now 750), Avengers' Tower Magnet (13; Tower
    Opto 1; 100 for 5.5 s - the game ends it itself at ~3.2 s, either way), TMNT's UP POST (19; RIGHT
    ORBIT; 2 s, stop CENTER LOOP closing - its table's post now stands while the ball comes round), VAN
    DIVERTER (20; RAMP RIGHT EXIT; 4 s, stop VAN ENTER OPTO closing) and Lower and Upper Locks (9, 10;
    2 s), and Rush's RAMP DIVERTER (23; LEFT RAMP ENTER; 80 for 5 s, stop `d3` RIGHT RAMP EXIT OPTO
    reading 1). A timed hold ends at its time, its stop input, the rule taken off or a `4d`. Open:
    Rush's stop reads 1 with the opto clear (active low, a ball reads 0), so read as a level it ends
    the hold at the next change on the board - as here - and read as a change to 1 it would hold until
    a ball has passed; the node firmware is encrypted, and the Rush table runs no diverter, so nothing
    here tells them apart. (PAD's emulators hold every second power while the switch is made - its own
    comment calls that "the plain reading" of the fields.)
    **The board's own rule code** (Deadpool's pinnode 1.33.0, its 0x41 handler and per-tick driver
    service run in our bench with scripted inputs, 2026-12-07) settles the flippers: a trigger closing
    fires at once; a held rule (byte 45 set) stops the coil the moment its trigger opens, mid-pulse
    too, and fires again on the next closing; the lockout (time 3) runs from the fire, and any change
    of the trigger inside it starts it again without a fire - a flipper's lockout is 0, so nothing
    locks it out (a sling's, 192 ms on Deadpool's, runs from its switch's last change). Before
    2026-12-07 the lockout ran from the pulse's end: a flipper pressed again within 40 ms of its last
    fire was lost, and stayed down while held. The end-of-stroke switch (rests closed, opens at the
    top of the stroke) ends the pulse within byte 45's time once open, but no sooner than time 2 after
    the fire (Deadpool: 40 ms pulse, 32, 5 - so 37-40 ms), and closing again in the hold, the flipper
    knocked back, fires the pulse again up to byte 44's count a fire. The board acts only when it
    opens, so a table that leaves it open and one that sets it from the flipper's angle (the
    converters do) both see the pulse end on time; before 2026-12-07 its closing cut the pulse.
    A switch byte is 0x40 | input, with 0x80 when the input counts at a 1 on the wire - which the
    board reads as it is: a closed switch 0, an active-high one 1 (King Kong's Kick Target, 0xc5,
    fired on its release before 2026-10-12). Bytes 33 and 34 (the spike2docs notes' 34 and 35)
    name inputs the board drives itself - King Kong's Punchback Fired Virtual (0xe6, node 9 input 38,
    its Kick Target rule) and Spider Magnet Fired Virtual, D&D's Magnet Virtual CB (0xe0, node 9
    input 32, its cube magnet). `SPIKE2_NODECMDS=41` logs them. Their levels are the board's own
    (pinnode 1.33.0 and 1.41.0 run in the bench, their 0x11 reply read back, 2026-12-18): "fired"
    reads 1 from the rule's arming and 0 from a fire by its trigger until the coil's run ends - the
    pulse and the second power, timed or held - and "locked out" reads 1 from that fire until the
    lockout has run, 0 after; 0x80 changes neither, a run the CPU starts (0x40) drives neither, and
    the CPU firing the coil itself or taking the rule off ends "fired" at once.
    The games' switch tables say which edge they act on: D&D 1.11 on CB reading 0, the run's start -
    60 ticks later (about 1 s) it holds the ball itself, inside the rule's second power (0.9 s at 0xff,
    then 1.6 s at 0x30) - and King Kong, Godzilla, Jurassic Park, Avengers and JAWS on their Fired
    Virtual inputs reading 1, the run's end. Before 2026-12-18 the level went with 0x80: D&D's hold
    came a second after the rule had let go, and the cube dropped its ball.
    0x41 with the coil alone takes its rule off: the game does so for every flipper, sling and pop
    when a ball drains, at a tilt and when the game ends, and arms them again with the whole rule at
    the next ball's start (King Kong 1.00, our harness: node 8's coils 0, 2, 3, 5, 6, 7 and node 9's
    0 and 8 at each drain); a ball search takes a coil's rule off around its own pulse of it. Before
    2026-11-23 it was "not understood", and a game's flippers and slings worked on after it ended.
    Solenoid 33 is GAME ON, as SAM's and Spike 1's: on while a flipper's rule is on, so a table
    switches its own VPX slings and pops with it (`SolCallback(GameOnSolenoid) = "vpmNudge.SolGameOn"`).
    `vpmNudge.TiltObj` = the table's slingshot walls and bumpers, and `vpmNudge.SolGameOn False` at
    init.
  - **Fire as the rule says**, the one-byte 0x40 [coil]: the rule's first power for its first time,
    then its second power for its second time (bytes 4-6), ended at once by the rule's stop input
    (switch byte 6), and no run at all with that input already active. Jurassic Park's raptor
    motor (`41 01 33 1027 00 0000 ...` stop 0x56: 10 s at most, no hold, until Motor 1 closes)
    runs so; Rush holds its side scoop's TROUGH LOCK (18) so - `41 00 ff 2000 50 b80b ...` stop
    0xd0 with a ball on Lower Side Scoop: 0xff for 32 ms, then 0x50 for 3 s until Side Scoop Opto
    reads 1 (open), the short 0x40 re-sent about every second while it waits (harness: held at 80
    until the opto opened; before 2026-11-13 it was a 32 ms pulse a second). With the opto open
    already the 0x40 does nothing, and after five tries the game fires the coil in full (32 ms,
    then 0x40 for 5 s) once a second until the ball has left. (Found by PAD - Pinball Asset
    Decryptor, https://github.com/davidvanderburgh/pinball-asset-decryptor, MIT, (c) 2026 David
    Vanderburgh - for its rule `41 00 ff 0300 50 2c01`; confirmed in our harness.) Open: a full
    fire with the rule's stop input active is cut at the node's next switch change, not at once.
  - **Board ticks**: a board reports 1000 ticks a second here (real driver and stepper boards
    1280); the game converts the times it sends (pulses, debounce) with the rate the board reports,
    so 1 tick is 1 ms throughout and nothing depends on the real rate.
  - **Optional boards a model has.** A title's program serves every model, so an LE's own
    equipment is marked optional in its board table and does not answer unless the driver names it
    (`SPIKE2_BOARD(n)` in `spike2.c`; the harness: `--board n`, or `--optional-boards` for all).
    Dungeons & Dragons LE fits node 10, the stepper board that turns and nods its dragon, and node
    12, its topper (a treasure chest: lights and a lid motor, below). Black Knight: Sword of Rage
    fits its topper too (both models, below).
  - **Backbox speaker lights.** Node 7 on sixteen titles (both models where there are two): a
    ws2812node with 69 channels, 23 RGB lights, each channel 3n green, 3n+1 red, 3n+2 blue, all
    marked optional. They are fitted, so the game drives them (a sweep at boot, then its own
    levels) and they are lamps, by the game's own numbers: Deadpool, Dungeons & Dragons, King
    Kong, Metallica Remastered, John Wick, Elvira's House of Horrors, Jaws, Uncanny X-Men and Star
    Wars 220-288; Jurassic Park 227-295; Venom 420-488; Led Zeppelin 500-568; James Bond 007
    520-588; Rush 600-668; Godzilla 620-688 (so the core takes 128 lamp columns, 1024 lamps, not
    78). Foo Fighters numbers its own 220-288 too, which are also its flashers (220-233), its
    shooter lane's lights (235-237) and the LE's cabinet lights (240-527): here they are 600 higher,
    820-888 (`SPIKE2_INIT_SPEAKERS`; its topper's go up to 725). The device list gives both
    numbers.
  - **Cabinet lights** (Expression Lighting, the strips along the cabinet's sides). Node 2 on six titles: a
    ws2812node with 288 channels, 96 RGB lights, all marked optional; the channels are in the speaker
    lights' order (green, red, blue) and the numbers in red, green, blue order. They are fitted and
    are lamps by the game's own numbers: Rush and Led Zeppelin 200-487, Foo Fighters LE 240-527,
    Metallica Remastered and John Wick 300-587 - L 1-48, then R 49-96 - and King Kong 600-887, 1-96
    without sides. The Pros of Rush, Led Zeppelin, John Wick and King Kong have them too, Foo
    Fighters' Pro does not. The games' EXPRESSION LIGHTS MODE and its adjustments set what they show;
    King Kong turns its own off as a ball starts, and in play lights them for shots and modes. The
    other titles' board tables name a node 2 as well, but no LED is on it.
  - **Toppers: the numbers a table uses.** Each title's program looks for its topper's board, which its
    table marks optional, and uses it when it answers: there is nothing to switch on. Fitted for
    every title (lamps and switches by the game's own numbers, a solenoid's level 0-1; Stern's universal
    topper, node 14, which most of the programs list too, does not answer):
    - Dungeons & Dragons LE, the treasure chest: lamps 300-312 the chest, 314-326 gold, warrior, eyes
      and torches, 328-333 its sides, 335-343 its lid (RGB); the lid is mech 2 (0 open on the teeth, 500
      shut, 1000 open on the gold), which the library moves, closing 232 Teeth, 233 Closed (1.10 on)
      and 231 Gold itself.
    - Black Knight: Sword of Rage, both models, the knight's head: lamp 200 Flame Panel, 201-203 Face
      (R, G, B), 207 and 208 Left and Right Eye, 210-212 Left Side, 213-215 Right Side; solenoid 54 its
      place up (45/255) - centre (85) - down (114), 55 left (74) - centre (93) - right (112). 0 (the
      coin door open) means "stay". No switches.
    - Batman 66, every model, the LE/SLE Topper: lamps 176 Bat Signal, 177 Logo, 178 and 179 beacons,
      180-191 Mars Lights, 192-197 Robin GI, 199-204 Batman GI, 208-212 and 215-218 speaker lights.
      Nothing moves.
    - Lights only, nothing in play depends on them (every model and version of the title): Aerosmith 165-179
      Wing Left 1-5, 180-194 Wing Right 1-5, 195-209 Logo 1-5; The Beatles 170-183 Lamps 1-14 and
      186-196 the letters of BEATLEMANIA (single lights); Guardians of the Galaxy 300 Front, 301-315
      Center 1-5, 316-324 Right 1-3 and 325-331 Right LED 1-7 (single), 332-340 Left 1-3 and 341-347 Left
      LED 1-7 (single); Iron Maiden and its Beastie Boys MOD, the Spitfire (single): 220-224 Back Left,
      225-229 Back Right, 230 Pilot, 231 Plane, 232 and 233 Left and Right Wing (its other topper, node 13,
      240-253, is not fitted: the game picks by the board that answers); Stranger Things 180-395,
      Topper 1-72; James Bond 007 200-514 and Bond 60th 180-494, Topper 1-105. RGB lights are three
      lamps each, red, green, blue.
    - Lights only, and the game offers more with the board there (every model and version): Avengers:
      Infinity Quest (single) 220 and 221 Dr Strange's Hands, 227-234 Back, 242 and 243 GI Strips, 244-249
      the Infinity Stones (collect topper gems, Gem Mania); Jurassic Park and the Home model (single) 200-202
      strips, 203-206 torches, 207-214 Back, 215-226 the letters of JURASSIC PARK (topper letters, GOAT
      Mania; the Home model a collection over its shots, with an award); Metallica Remastered (RGB)
      600-701 the logo, 702-725 Front (And Justice For All Multiball); Godzilla 200-217 Tanks, 218-223
      Panel Left, 224-286 Heat Ray, 287-292 Godzilla, 293-298 Panel Right (RGB), 306-308 Flame Panels,
      309 Godzilla Flasher (a topper rule and a challenge); JAWS (RGB) 300-389 Back, 390-407 and 480-497
      Front Left and Right, 408-479 the Billboard (Exclusive Topper Mode); Venom (RGB) 271-282 Left
      Bottom, 283-294 Lasher, Riot, Phage, Agony, 295-300 Left Spotlights, 301-312 Right Bottom, 313-327 Ghost
      Rider and the bike, 328-333 Right Spotlights, 334-336 Flash, 337-357 Gwen, Peter, Eddie, Hulk,
      Wolverine, Captain, Ghost Rider's portrait (Ghost Rider as a character).
    - Hobby servos (every model and version; a servo is a solenoid whose level is its place, n/255 below;
      0, a board just started or the coin door open, means "stay"):
      Led Zeppelin 180-182 Left GI and 183-185 Right GI (RGB), 186-189 Front, 190-193 Back, 195 Spotlights;
      29 Left and 30 Right Servo (42-148).
      Teenage Mutant Ninja Turtles 200 Back Left, 201 and 202 Building Left, 203 Michelangelo, 204 Technodrome
      Left, 205 Leonardo, 206 and 207 Back Right, 208 and 209 Building Right, 210 Raphael, 211 Technodrome
      Right, 212 Donatello; 30 the eyeball (125-248).
      Elvira's House of Horrors 200-204 Gargoyle Left, 205 Skull Left Eyes, 206-208 Center, 209-213 Gargoyle
      Right, 214 Skull Right Eyes, 215 Lid GI; 54 the lid, a coil and no servo: with a scream it opens, 1 for
      0.1 s, then 0.25 for 2.5 s, and falls shut (one time in five, by two adjustments: read in the program,
      not seen in the harness).
      Foo Fighters (RGB) 530-715 the band, their risers, the UFOs, the Foobots and the stage lights (623-658),
      720-722 Glasses, 723-725 Mouth; 54 the head, 150 - 200 (centre) - 250; its switches 241 and 242
      only serve the service menu's centring.
      King Kong (RGB) 300-371 the marquee's GI 1-24, 372-443 its Top 1-24, 444-479 left corner, top and
      back, 480-491 Kong left and right, 492-527 right corner, top and back; 54 the body (81-111), 55 the
      left arm (58-95), 56 the right arm (75-134). With it the game has a mode of its own.
      Star Wars LE and Pro, C-3PO (RGB; nodes 13 and 15): 300-374 Front Panel 1-25, 375-392 Lower Left,
      393-401 and 402-410 Left and Right Eye, 411-428 Lower Right, 429-479, 480-530 and 531-581 Left, Center
      and Right Panel 1-17, 582-584 Right Screen; 54 the head up/down (75-95), 55 left/right (80-106).
      The game's other topper, R2-D2, runs beside him: with the motors, below.
    - With a screen: The Mandalorian, both models: 200-295 Topper 1-32 (three lamps each, green, red,
      blue: not red first), and the picture is display 1, 1280x800, dark around what it shows, to be
      read from left to right (a hologram in glass on the machine): logos, scores and high scores
      in attract; in a game the Beskar meter, a hologram (the Mythosaur, the Child ...) and six
      weapons. With it the game has modes of its own (Mandalorian Madness, Beskar Bonanza, a Topper
      Challenge: read in the program, not played in the harness). Nothing moves, no switches.
    - Dungeons & Dragons Pro: the LE's treasure chest and its numbers, but the lid is mech 0 (the Pro
      has no dragon steppers).
    - With a motor the library moves (every model and version; it closes the topper's switches itself, so a
      table only draws the place it reads from the mech, below):
      Deadpool (single lights): lamps 180-191 Back Left and Right 1-6, 192 Hand Spotlight, 194 the LED
      strip; mech 0 (0-359 degrees), Motor Up 220 at 0, Mid 221 at 120, Down 222 at 240: that order
      round is chosen, no text of the game's tells it.
      Rush: 500-529; the drum of four awards, the LE's mech 2, the Pro's 0 (0-359): Extra Ball, front
      left, 220 at 0, Advance Time Machine, back left, 221 at 90, Millions, back right, 223 at 180,
      Frenzy, front right, 222 at 270 (which way it turns is chosen). 224, the Topper Frenzy Switch, is
      the player's to
      press: a table closes it.
      The Munsters: 200-214 (single), solenoid 30 the raven; the clock, mech 0 (0-359, 12 o'clock at 0),
      Topper Hour 227 at every 30, Topper Home 226 at 0. Its motor's line has lamp number 1 as the Coin
      Enable has: 1 stays the Coin Enable.
      Uncanny X-Men (its MOD too): 400-404; the LE's mech 1, the Pro's 0, 0-1000: Opto 1 (120) at 0,
      Opto 2 (121) at 500, Opto 3 (122) at 1000.
      John Wick (RGB): 600-866; the hourglass, the LE's mech 1, the Pro's 0, in steps within its turn of
      200: its opto 241 at 0, upright at 196, turned over at 96.
      Star Wars LE and Pro, R2-D2 (node 12): 201-207; his head, the LE's mech 1 (0 stays the fork ramp),
      the Pro's 0, 0-1000: Away 180, Mid 179, Home 178 (0, 500, 1000).
      Star Wars Home Edition, R2-D2: 194-196; his head, mech 0, 0-1000: Away 180, Mid 179, Home 178 (0,
      500, 1000).
  - **Spike 2's stepper board**, tmc5041node (D&D's dragon, Bond's score reels): six motors (three
    TMC5041 chips of two), as the spike2docs notes (below) read its firmware. 0x32 sets a motor up
    (19 bytes): [motor][keep position][home distance, u16][limit A][limit B][run, hold current]
    [home speed, u32][stall threshold][u16][u16][replace moves]; a limit is 0x40 | (motor << 1 |
    side), one of the chip's two reference inputs, and the board's input of that number. After a
    set-up the game takes the motor to be at home; nothing moves. 0x31 is a relative move:
    [motor][distance, s16][top speed][acceleration][deceleration, u32 each][u16]; a move while
    one runs replaces it, or is refused without "replace moves". 0x34 [motor][direction] homes:
    the home distance at the home speed, stopped by limit A going negative (direction 1: D&D's
    Dragon LR/UD Home) or B going positive (0: Bond's reel optos); at the limit already, no move.
    0x33 stops, 0x30 is a bit per moving motor, 0x38+m the status: [position, s16][progress, u16]
    [flags: 0 set up, 1 moving, 2 at a limit, 5 move refused (cleared by the read), 6 homing, 7
    at its destination]. Speeds are taken as steps a second (a trapezoid ramp): Bond's reels
    turn 20 steps a digit in ~0.1 s and spin at 600, home at 75; the dragon moves at 144.
    The axes: a home distance of 0x7fff means one that turns (Bond's reels: 200 steps a turn, the
    opto over 3 of them); else a linear axis that long (the dragon: 225), its limits at the ends.
  - **Driver off, 0x4d** [driver]: a driver's pulse and hold end now. Jurassic Park raises its up
    posts with a full pulse and an 8 s hold (`40 06 ff 4000 40 401f`) and drops them with this when
    its rules say (2026-10-23 - unmodelled, every post stood 8 s: the Control Room post over the
    centre shot, the left return lane's by the outlane); the T-Rex jaw and magnet end so too.
  - **A pinnode's own motors** (Jurassic Park's T-Rex, all on its upper playfield board, node 9;
    the board drives them from its own LED lines - Stepper Ph0/Ph1/Enable, Motor A Enable/Control -
    which the game lists as motor LEDs). Its **stepper**, stepped in software (up to five), in
    Spike 1's shorter set-up: 0x32 [motor][steps a turn][u16][first LED line][home input, 0x40 |
    input][...] (JP: `00 c8 0000 05 c7 00 3d0a` - 200 steps a turn, Stepper Home at input 7, the
    middle: an axis that turns). Its move 0x31 is relative with 16-bit figures a millisecond in
    1/65536: [motor][distance, s16][speed][acceleration][deceleration][u16] - 0x3333 is 200
    steps a second, the ramps 0x13a9 300 a second squared (in 1/256 more); JP sweeps the head
    -35 / +70 / -35 at a game's start, whole turns (-200 at 150, ramps 250) as it thrashes. The
    status is the stepper board's. Its **motor channel**, set up with 0x51 [channel][position input
    A][B][watch input][...] (JP: A T-Rex Up, B T-Rex Down, no watch input): 0x55 [channel][input,
    0x40 | input][00][power][time, u16][flags] runs it toward A (flag 0x04) or B until that input is
    active - JP sends its head to Mid with `00 45 00 80 204e 02` from Up, `...06` from Down, 20 s at
    most; no end stops it (with no input, bit 6 clear, and flag 0x02 it stops at the end it heads
    for, status 0x80); 0x53 / 0x54 [channel][power][byte][time, u16] run until A / B (only that end
    stops it), 0x58 [channel][time, u16][power][flags] for a time, through both ends (then 0x800).
    As pinnode 1.33.0 runs them (its own code in a bench, 2026-12-09; every Spike 2 set here ships
    it): an input byte with 0x80 is active when its wire is high - a switch OPEN (Elvira's house
    ramp is at Up / Down when that switch opens); a run already at its input when it is sent ends at
    once, not running; after an arrival the board drives on for the set-up's settle 1 (bytes 15-16 of
    the 0x51 data, ms: Batman 66's turntable 1250, Elvira's diverter 500, Iron Maiden's ramp 175 and
    diverter 400) and waits out settle 2 (bytes 17-18) with the drive off, "running" all the while
    (mech: the drive through settle 1). The time is a countdown in board ticks (the game converts its ms
    with the board's rate), 0 for none (Black Knight sends 0 so), and each closing of the watch input
    starts it over, as in the 0.52 firmware's motor loop (`src/spike1/spike1_devices.cpp`); a run
    whose countdown runs out ends with 0x40. 0x51 stops the channel and clears its status (0x57 sets
    it up without either here; 0.52's clears the status too, and no title here sends one); 0x56 stops it, ends a settle and clears 0x40 (and bits 7 and 8), keeping 0x08 / 0x10 /
    0x20, as 0.52 does (`status &= 0xfe3f`). 0x52 answers [figure, u16: the input the channel last
    stopped at - Elvira's motors and Batman 66's turntable take their place from it][status]: bit 0
    running (settling too; also the first answer after a start), bit 1 toward A, 0x400 settle 1 done,
    and how the last run ended, kept until the next: 0x08 at A, 0x10 at B, 0x20 at its 0x55 target,
    0x40 time up - NOT the inputs' levels. JP's head reads them so (0x1d1f08: 0x08 = ended at Up, a Mid miss
    when Mid was the target; 3 misses in a row = tech alert "CHECK SW. 65", 2 arrivals clear it,
    kept in NVRAM `trex_vertical_motor_errors`); with levels, every move away from Up or Down
    counted a miss at once. A channel set up with an **encoder** (0x51 names both its fifth and sixth
    bytes with 0x40: James Bond 007's jetpack, below) is another thing: the board runs that motor
    on its own (`encoder_command()`), as the 0.52 firmware runs Spike 1's Slimer. Spike 2's set-up
    has two more bytes: [channel][home][away][watch][encoder A][encoder B][0][enable output]
    [out down][out up][ramp][0][least duty][2 bytes][settle, u16][settle, u16], inputs as bit 6
    used, bit 7 active when the wire is high. 0x53 homes (down until the home input is active),
    0x55 [channel][target, s16][speed][time-out, u16][flags] goes to a count - the duty ramps up,
    holds and ramps down to the least duty, and the board stops on the exact count - and 0x52
    answers [count, s16][status]: bit 0 driving, 1 down, 3 homed, 6 time-out. The board counts its
    own mechanism: the home switch closed below count 0, the two encoder inputs a count apart, 50
    counts a second at full duty, no stops (harness `--encoder-motor` sets them). The loop runs at
    the rate the boards report (1000 a second), so the game's time-outs hold. Its mech is the
    count. The library moves JP's head and closes Up / Mid / Down (motor toys, below); with
    `SPIKE2_TOYS=0` the channel's drive is PinMAME's mech, and the table moves the head and closes them.
    Iron Maiden runs two channels on its node 9: the Sarcophagus lock's ramp (`00 58 59 ...`: A Ramp
    Motor CPU Unload, B Load; along it CPU Unload, Flat, Unload, Load - the game's own position table,
    0x545a88, whose order its moves take their direction from) and the diverter (`01 41 40 ...`: A
    Diverter Motor Down, B Up), and homes both at A (harness: with Up / Load closed it runs them
    until Down / CPU Unload toward A, `...06`; at Down / CPU Unload it sends nothing). With neither
    end closed it tries B first (until Flat / Down, `...02`), and A after that run's 20 s.
    **Dungeons & Dragons' topper** (node 12, a coil4node) runs its chest's lid the same way, on
    channel 2 (`02 45 44 ...`: A Topper Mouth / Teeth, B Topper Gold). The lid is shut between the
    two: open on the teeth one way (the mimic), on the gold the other. 1.11 runs it (1.10 has the
    same switch table; not run here) with 0x58, toward A (`58 02 8813 40 04`: 5 s at most - the "Chest Motor Seek Timeout" - at
    power 0x40) or B (`...00`), and the game ends each run itself with 0x56 the moment it sees the
    switch it wants: Topper Teeth, Topper Gold, or Topper Closed (233) on the way back; at power-on,
    with Topper Closed open, it tries 0.65 s each way and then leaves it (no technician alert). 1.01
    runs every move with **0x5b** [channel][A wanted][B wanted][power][time, u16][flags: 0x04 toward
    A]: the ends' inputs as the board masks them (1 << input, cut to a byte: only inputs 0-7 of a
    word show at all). With both ends inputs and that pattern there already it runs nothing (0x08 /
    0x10 as A / B are made); else it runs until A is not made and B shows the second byte's bit 0 -
    all the board keeps of it - then arrives and settles as any run, or to its time (0x40): pinnode
    1.33.0's 0x53d4 and its loop's state 4, the same code in coil4node 1.33.0, benched 2026-12-09.
    1.01's chest (0x478c0) shuts the lid with `5b 02 00 00 80 8813` - flags 0 from the Mouth side, 04
    from the Gold side - until neither is made; its switch table calls the two active-high where the
    set-up reads them active-low, so a switch the board reads made is open to the game, and shut is
    both closed. Its opens (`01 01 ... 00` to the teeth, `00 01 ... 04` to the gold) wait for a 0x08 /
    0x10 that board never gives them: each ends on the 5 s time-out, the game's error path. It has
    no Topper Closed. The service menu's Device Tests, Topper Chest
    Motor, steps the chest (Teeth, Close, Gold, Close, Chatter) - with 48 V on (the interlock closed;
    with the door open the game sends nothing). The program's adjustments: Chest Motor Disabled,
    Speed (128), Seek Timeout (5000 ms), Gold- and Teeth-to-Closed Travel Time (200 ms); 1.11 adds
    Allow Topper Attract Sounds. There is no "topper installed" setting: the game finds the board.
    The board drives some of its inputs itself - the limits, and its "at Destination" and
    "Stopped" (Bond), "Reset Detected" (D&D) - and they read **0 on the wire when asserted**,
    whatever the title's active-high flag: the game's switch table keeps the raw level and its
    switch handlers run on a fall to 0 (Bond 0xe4bb4, 0xe46a8). Bond's reel calibration (0xc6758:
    +16, home, +bias) waits each phase for "at Destination" to fire, and counts its opto's
    falls to check a reel reached 0; with those inputs the other way up (before 2026-10-12) every
    wait timed out, so it calibrated again every 5.6 s - the "re-homing" (and, it seems, the slow
    end-of-ball bonus, which shows on its reels; not checked here: the harness drains no ball).
    D&D's dragon reads the status every 2 ms, sends each move as its target less the position, and
    ends a move on flag 7 (0x7361c) - which the board never sent, so its dragon moved once.
    `SPIKE2_NODECMDS=31,34,38` logs every frame of those commands with its reply, and (38) the
    board's own inputs as they change.
  - **Virtual switches** a board reports of itself (Bond's "Reel 1 at Destination Virtual") get
    no number when a real switch has theirs (Bond's Left Coin, 101), so the number reaches the
    switch the manual means; the driver leaves unnumbered switches out.
  - **A second LCD** on the CPU board's LVDS port shows itself by its backlight
    (`/sys/class/backlight/backlight_lvds.0`), which the game then dims and switches; without it
    the game draws as if on HDMI. Off by default (`config::lvds_panel`, the harness's `--lvds`):
    Bond's one LCD, its 7" playfield panel, is drawn the same at 800x480 either way.
  - **Bond's wheel angle sensor** (0x61 to node 9: [input base][threshold, u16] -> [u16][s16];
    Bond 0x3ab498): a 10-bit absolute angle with fault flags in bits 10-11 (the game drops a
    sample with either), and a signed figure whose largest magnitude between reports the game
    scales to the wheel's speed; the game sets its "moved" flag when the angle is more than the
    threshold from its reference, the short way round. Bond sends `61 20 0f 00` (inputs 32-43,
    switches 71-82; threshold 15 of 1024) at boot and again on each 0-to-1 edge of base + 11
    ("Angle Sensor Threshold", within 8 ms in the harness). Base + 0-9 are the angle's bits,
    base + 10 "Weak", all active high. A table turns the wheel by setting the angle's bits (a
    closed switch a 1); the board drives
    base + 11 to 1 once the angle has moved past the threshold from the angle last reported, and
    the 0x61 that reads it puts it down; the figure is the signed angle moved since that report.
    Harness: 3.5 turns in 3 s (switches 71-80 set from a script) - 55 reads, each with the angle
    and its move; that the game then scores the spin is for a table to show. (The re-read on the
    edge was found by PAD, Pinball Asset Decryptor, MIT, (c) 2026 David Vanderburgh.)
  - **LED bank form**, for boards past 96 channels (optional toppers and cabinet strips: Stranger
    Things' topper, node 12, 216 channels; Bond's, 315; King Kong's, Star Wars', Deadpool's and
    Rush's cabinet or topper boards): an update with the B field (bits 2-4) at 0x10 has a byte
    [bank << 5 | the real B field] first, and reaches channels bank x 96 on. Every such frame of
    the twelve titles here (optional boards fitted) has bank 1-3 there, none the plain "one fade
    time" meaning; before 2026-11-13 Stranger Things' bank frames were "not understood" and a
    board kept 96 channels (a channel past 255 also wrapped in the device list: Bond's topper had
    channels 0-58 twice). A board keeps 8 x 96. (Found by PAD; the frames' lengths add up only so.)
  - **The cabinet identity record**, EEPROM 0x50 bytes 0-51, is blank (0xff) in every machine
    here: no title writes it. Stranger Things 1.13 reads it once at start-up, from its display
    thread (0x3b28ec, 52 bytes at 0): a seed word and twelve obfuscated bytes - serial, a word and
    a 4-character model code, a 16-bit check; "999" means the build's own model. One that does not
    check reads as all zero, and its model classifier (0x3b2d54) then returns the class the Pro
    codes get (5; the build's own, LE, is 4) - the projector still draws, so nothing found uses it
    yet. Writing a "999" record would need the obfuscation and the check worked out (PAD found the
    record; its donor image is a real machine's and is not used here).
  - **The codecs' 0x24** (CHIP_ANA_CTRL, reset value 0x0111 in the SGTL5000's data sheet) reads 0:
    the game polls it 250 times, 1 ms apart, at start-up, then gives up and writes none of the
    codec set-up - once (Rush, Deadpool, Stranger Things, 2 minutes each; PAD's machine re-ran it
    every ~924 ms, ours does not). Seeded with 0x0111 it passes at once and writes its set-up at
    ~1 s; not done, the sound path does not read those registers. `SPIKE2_I2C=1` logs the
    EEPROMs' and codecs' traffic.
  - **Game validation.** While it stands idle (from about 2 minutes in), the game checks the
    digests of ./game, ./conagent and the kernel, mounting the card's boot partition for it
    (`/bin/mount /dev/mmcblk0p1 /mnt/boot`, then /mnt/boot/zImage; the names and the digest are
    obfuscated in the program; Bond 0x2e5730), and keeps the results in a record in EEPROM 0x50
    (0x214-0x293, byte 0x240 for the kernel: 1 good, 2 wrong, 3 unreadable). With one bad, a game
    shows "Game validation error, Update SD card" across the top of the LCD. Here nothing can
    mount a partition, so the set carries the kernel as boot/zImage (`make_romset.py --boot`;
    the users' builder always), which the machine sees at /mnt/boot/zImage. A record already
    marked bad mends itself at the next check that passes.
  - Not modelled: frames scrambled for boards at protocol level 2 (none of Aerosmith's is), 0xfc
    (a 16-byte query, answered with zeros), Deadpool's 0xf2 (answered with zeros) and 0x4d (one
    frame to its second playfield board at start-up), the toy box's limit motor.
- `../spike1/spike1_vfs.*` - shared as it is.
- `spike2_set.*` - the ROM set, read on demand: a stored zip mapped whole (its central directory
  read, ZIP64 included), or a folder of the same files, each mapped. A zip entry's local header -
  where its bytes start - is read when the game opens the file (`spike2_linux::open_file()`), not
  for all of them at start: on a cold hard disk that was a seek per file, 10 s for Aerosmith's
  1322.

## Building and running the harness

dynarmic is not vendored (the top-level README.md says which); ANGLE is not built here (the VPMU package's
Windows build makes it with vcpkg's `angle` port) - any build's `libEGL.dll`/`libGLESv2.dll` will do.
No H.264 decoder is needed to build: the system's is used at run time (`spike2_h264.h`):

```sh
cmake -S cmake/spike2boot -B build/spike2boot -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DSPIKE2_DYNARMIC_DIR=<dynarmic with externals>
cmake --build build/spike2boot
MSYS_NO_PATHCONV=1 build/spike2boot/spike2boot --root <extracted root> --game /games/aerosmith_le/game --seconds 30 \
      [--gl <ANGLE directory> [--frames <dir>] [--frame-ms <ms>]] [--nvram <file>] [--trace] [--trace-hle]
```

Harness options: `--switch <s>:[!]<name>[:<ms>]` closes a switch by name for a while, or with `!`
opens a normally closed one (e.g. `--switch "15:LEFT COIN:100"`, `--switch "9:!COIN DOOR
INTERLOCK:9000"` opens the coin door), `--outputs` prints coil changes as they happen (on, off,
and "at N" when a pulse turns into its hold) (and
`--led <name>`, repeatable, that LED's level changes - e.g. KK's `X1` insert after a hit on X1),
`--tv` the lcdnode's (Batman's Villain Vision's) still as it changes and its brightness after a fade,
`--mechs` each mech's place when it starts and stops moving, `--encoder-motor
<node>:<channel>:<low stop>:<high stop>:<counts a second>` an encoder motor's mechanism (counts from
the edge of its home zone; with none, no stops and 50 a second),
`--balls <n>` puts n balls in the trough (a full trough by default), `--hook <addr,...>` logs
every call of the program's functions at those addresses (r0-r3 and the likely callers; the
first instruction must not be PC-relative), `--optional-boards` lets the optional
boards answer, `--gl <dir>` draws the LCD with ANGLE from that directory, `--frames <dir>` saves
what it shows as PNG every `--frame-ms` (1000), `--nvram <file>` starts from a saved machine and
saves it at the end, `--written <dir>` saves the files the game wrote, `--dump <file>` its
writable memory at the end (taken before the power-down `--nvram` does: the game's power-loss handler
changes some of its state), `--dump-at <s>:<file>` (repeatable) the same at a time of the run,
`--dump-range <lo>:<hi>` (hex) only those addresses in each, 4 KB runs of zeros left out (the
program's data and bss: ~1 MB, not ~450), `--keeper <drain after s>[:<switch>[:<every s>]]` moves
balls as Spike 1's harness `--balls` does (a trough fire serves one to SHOOTER LANE, the auto plunger
or a 1.5 s plunge launches it, it drains on time; the switch closes every few seconds while a ball is
in play), `--backtrace <device>` logs the likely callers of each write to a device
(`futex:<address>`: of each wake there; `hle:<function>`: of each call to a host function),
`--decode <clip>[@<n>]` decodes one clip on its own (timing, and its middle picture, or picture n
from 0 in the order shown, as `.ppm`; the decoder it uses on stderr; with `--sums` each picture's
time and an FNV-1a checksum of its bytes, to compare decoders), `--model <code>` writes a blank cabinet record naming that
model (Batman 66, below). At the
end it prints the node-bus frames per command and board, the lamps lit, the coils on and where
each thread waits.

`--root` is the SD card's root partition extracted, with the title's folder from the games
partition under `games/` (a junction is fine). Or the ROM set as PinMAME reads it: `--set
aero_115h.zip --folder aerosmith_le` (the zip, or the set's folder; mapped, not copied).
dynarmic: `azahar-emu/dynarmic` (2026-09-26, `a466015`) with its `fmt`, `mcl`, `robin-map`,
`xbyak`, `zycore`, `zydis` submodules, and the two patches in `src/spike2/dynarmic`, which configuring
the build applies to the checkout (with git; one already there is left alone): constant propagation keeps
a flag-setting AND/EOR/OR or NOT (folding one away tripped an assert), and the NEON narrowing add and
subtract, VADDHN, VRADDHN, VSUBHN and VRSUBHN, which `a466015` leaves out.

## PinMAME

The same split as Spike 1's: `src/wpc/spike2.c` is PinMAME's half (machine driver, CPU interface,
game data, switches, outputs, the LCD, sound, NVRAM) and talks to the subsystem only through
`spike2_public.h` (`spike2_pinmame.cpp`). `cmake/spike2.cmake` builds the subsystem as an OBJECT
library hooked into `cmake/libpinmame` and `cmake/pinmame` (off by default):

```sh
cmake -S . -B build/libpinmame-x64 -G "Visual Studio 18 2026" -A x64 -DPINMAME_SPIKE2=ON \
      -DSPIKE2_DYNARMIC_DIR=<dynarmic>
cmake --build build/libpinmame-x64 --config Release --target pinmame_shared --parallel
```

(`CMakeLists.txt` at the root is `cmake/libpinmame/CMakeLists.txt` copied there, as the
libpinmame build expects.)

- **The ROM set** is every file of the game folder plus the root-partition files the program
  loads (`ld-linux.so.3`, glibc, libstdc++, OpenSSL, ... `/etc/ld.so.cache`), each under its own
  path (`assets/lcd/.../0.asset` below the game folder, `root/lib/libc.so.6` for
  `/lib/libc.so.6`, and the boot partition's kernel as `boot/zImage`, which the game checks - see
  "Game validation"): one stored zip on the ROM path, `aero_115h.zip` (ZIP64 over 4 GB), or a folder
  `aero_115h/` holding the same files - the folder is looked for first. Only the small files are
  ROMs, which PinMAME loads and checks, in one `REGION_USER1`: the program, `conagent`, the node
  firmware, the libraries (Aerosmith 42 files, 14 MB; Deadpool 44, 15 MB). The rest - clips,
  scenes, `image.bin`, 2.7 GB (Deadpool) to 5.1 GB (Aerosmith) - the subsystem maps from the set
  (`spike2_find_set()` in `spike2.c`, `osd_get_full_path()` in both file layers) and the game reads
  as it goes. Two changes to PinMAME's zip reader (`src/unzip.c`) carry the zip: ZIP64, and a name
  with a `/` in it matched against the whole path, not its last part (hundreds of the files share
  a name). `scripts/spike2/make_romset.py` builds the zip and/or (`--folder`, hard links to the
  extracted card) the folder, and writes the ROM block; the block is the same for both.
- **Users build the set** with `scripts/spike2/Build ROM set.cmd` (drop Stern's
  `<title>-<version>.Release.<n>G.sdcard.raw.zip` on it; or `Build-Spike2RomSet.ps1 -Image <zip>
  [-OutDir <folder>]`), as Spike 1's builder: Windows PowerShell with C# for its .NET Framework, a
  window, the card read out of the download in a few forward passes, nothing extracted, and
  `<set>.zip` written stored (ZIP64 over 4 GB) to VPX's PinMAME roms folder by default, its ROMs
  checked against the set's CRCs. The same files as `make_romset.py`'s zip, in the same order. It
  reads the boot partition (FAT) for zImage, and the root (ext3) and games (ext4: extents,
  flex_bg) partitions whole up front - every inode in use (inode tables through the bitmaps),
  then every directory - so a deep directory tree costs no pass per level and paths, through the
  image's symlinks, are looked up in memory; the game folder is the directory holding `game` and
  `image.bin`, and the extended partition's two ext4 partitions are read only if the primary ones
  hold none. Three passes (to the last inode table in use, ~4.5 GB in; the directories and the
  files' extent trees; the root partition's indirect blocks, in the card's first 348 MB), then
  one to copy, and the zip read back for the CRCs: from the downloads on a USB disk, Bond 38 s,
  Deadpool 77 s, King Kong 82 s, Aerosmith 108 s, D&D 130 s. A new set goes into the script's
  `KnownSet` table too (the ROM block's names, sizes and CRCs; the kernel's); a code version it
  does not know still gives a zip, named after its folder.
- **Custom versions**: a changed game the library has no set of (other videos, sounds or rules on the same machine) is
  `<game>_<name>.zip` with a `vpmu/custom.txt` in it, which the VPMU app writes (`src/vpmu-app/README.md`). The library
  (`src/libpinmame/customs.cpp`) gives it a driver after its own: its base's machine, the custom's name and its own ROM
  list, so its NVRAM is its own. One of an older SDK, whose program has no coil numbers, brings its base's in that file,
  by the program's names for the coils. `PinmameGetCustoms` lists those found, with the reason for any that can not run.
- **Start-up**: PinMAME loads the ROMs in under half a second. From a set already in the host's
  file cache the game is in attract mode in about 10 s; cold, from a USB hard disk, the reads at
  start-up (some 240 MB for Deadpool, page by page) hold it back to about 30 s. Loading every file
  as a ROM took about 60 s, every time.
- **Memory** (vpinball/pinmame#728 review asked that sets not be loaded into RAM): PinMAME loads
  only the ROMs (~15 MB); the set is mapped, so the host reads and may drop its pages. The guest
  holds what the game allocates (Bond 220 MB, Deadpool 440 MB, D&D and King Kong ~555 MB after
  2 min) plus the pages of its image files it has touched, copied in and kept (Bond 14 MB, D&D
  96 MB) - the same after 10 min. The heartbeat in the log reports both each minute.
- **I/O timing**: switches go to the machine and coil levels come back every millisecond (a
  1 kHz periodic interrupt, `SPIKE2_IO_HZ`), so a flipper button reaches the board that fires the
  flipper, and the coil reaches the table, within a millisecond each (once a frame, as before
  2026-10-12, was up to 16.7 ms each way; vpinball/pinmame#728 review). Lamps, mechs and the sound
  rate go once a frame. A motor stopped mid-move stays where it stopped.
- **Short switch closures** (2026-10-12, King Kong's "missing switches"): a ball through a VPX
  trigger closes it for a few ms, and VPX runs a frame's physics in a burst, so Hit and UnHit can
  land within a fraction of a millisecond. Two places lost them. (1) The driver samples the switch
  matrix each millisecond: the core now calls `core_swChangedHook` on every change `core_setSw`
  makes, the driver counts them, and a switch that changed and changed back between two looks
  reaches the machine as a closure and an opening. `core_setSw` clears the bit, stores the level
  and only then counts, so the driver reads the count before the level and leaves a switch whose
  level disagrees with the count's parity (a change half made) for one look, then takes what it
  finds - no spurious extra hit. (2) The boards: each shows every change of a switch, in order,
  and holds the level it shows for the input's debounce time (0x70: [input][on][off] in board
  ticks; a closure stands its "off" time, an opening its "on" time), a closure for at least
  34 ms: the game counts every change it reads, but takes some closures (KK's Start Button) only
  when two of its 60 Hz switch passes see them - in the harness a 25 ms closure starts a game at
  some phases of those passes, 34 ms at all (a fast spinner is counted up to ~25 turns a
  second). A change that came and went meanwhile
  shows next (`inputs_update()`). The boards' reflexes (flippers, slingshots) follow the switch
  itself at once. Proof (harness, KK, `--switch "26:X1:<ms>" --led X1 --led X2`): 2, 5 and
  100 ms hits on X1 all start its insert blinking apart from X2; no hit, no change. (3) The
  machine runs in bursts too (a frame's milliseconds at once, then a wait), so a flipper button
  tapped for 15 ms can come and go between two looks; reaching the board at the same moment, it
  fired the flipper for 0 ms (1 tap in 4 in the harness, before 2026-12-07). The hook stamps each
  change with a wall clock, and a change and change back in one look reach the machine as long
  apart as they came (1 ms at least, 250 at most); further changes follow from the next look on,
  so quick taps are not merged.
- **The input service** (since 2026-10-12, from the spike2docs notes): the bus is event-driven.
  A board raises a service request when an input in its service mask (0x71, four u16 words; no
  title sends one, so every input) changes as it shows it; the bridge's poll (the byte 00) names
  the lowest address with a request that may answer polls (traffic flags, 0xf0 [mask << 4 |
  values]: bit 0 request, bit 1 may answer), else 0; reading the inputs (0x10/0x11) clears it.
  The game reads only the boards the poll names (Bond 0x14681c), after making each answer once
  (f0 22 and f0 11 to all). The two bytes after the 8 input bytes are the age word: ticks since
  the inputs last changed, up to 0x7fff, bit 15 set when no request was pending. The game now
  reads a board when one of its switches changes - Bond in 40 s idle: 1-10 reads a board where
  it made ~3,570 (one every ~11 ms), node-bus bytes out 37 KB where they were 166 KB.
- **Switches and outputs**: the manual's numbers, as Spike 1's (see the top of `spike2.c`); the
  coin door interlock is 123 (Deadpool, Star Wars, The Beatles, Iron Maiden, Guardians of the Galaxy, Teenage Mutant Ninja Turtles, Batman 66, Led Zeppelin and The Mandalorian 124, Jurassic Park, Godzilla and Avengers: Infinity Quest 125, D&D, Bond, King Kong, Rush, The Munsters, Stranger Things, Foo Fighters, Metallica Remastered, John Wick, Elvira's House of Horrors, JAWS, The Uncanny X-Men and Venom 1024, Black Knight: Sword of Rage 1025), the DIP switches
  101-108 (1001-1008 on the titles whose own switches pass 100)
  come from the DIP settings. PinMAME's switch matrix has 128 places: 0-95 for the numbers 0-95,
  and the 32 above for whatever numbers above 95 the title has (the CPU board's inputs, D&D's
  cabinet, Deadpool's topper at 220-222), found by name and number when the machine starts
  (Foo Fighters uses 31 of them: its cabinet at 100-114, the CPU board's 17, the topper's 241-242).
  The lamps are the LED channels of the boards that answer - the CPU board's, the title's own and
  the optional ones this model fits - by their Light Reference numbers, up to the title's highest.
  The LEDs of an optional board that is not fitted never light (the bridge answers for an absent
  board and drops its frames), and may share the lamps' numbers: Foo Fighters' speaker lights (node
  7), 220-288 in the game, are over its flashers (220-233) and the shooter lane's lights (235-237),
  and their zeros overwrote those lamps every frame until 2026-11-14 (`spike2_pinmame_led_fitted()`);
  fitted since 2026-12-16, they have numbers of their own (above). A board motor's drive lines are
  LED channels too, and some titles number them as cabinet lamps: Batman 66's turntable and crane
  lines (node 9, 48-53) are 1-6, its Coin Enable, START, tournament START and Action Button R/G/B;
  Elvira's motors are 1-5, Stranger Things 1.12's screen ramp 1-2, Aerosmith 1.15's motor 1-3. They
  came after the cabinet board's in the game's table, so their levels kept those lamps dark (2026-12-19,
  users' "the Action Button never lights"). A line the board drives (a motor channel's set-up names
  it, 0x51 / 0x57 bytes 7-9: the enable as 0x80 | line, the two directions), a motor command's (0x50),
  a toy's lines and the LED table's motor class (0x80) now give way to a light on the same number; two
  lights, or two drive lines (the Mandalorian's mini playfield and Razor Crest, 173/174), on one number
  are as before (the last one's level). The driver takes up to
  1024 channels (Foo Fighters has 721, 512 were kept before: its upper playfield's lamps 180-196
  and 204 and flasher 232 never came out).
- **Jurassic Park's Pro** is `jpark_116` (1.16.0, 2026-11-27; Stern's `jurassic_park_pro` card: its own program,
  conagent, image.bin and 18 LCD scenes; it calls itself JURASSIC PARK PRO; the rest is the LE 1.16.0's, `jpark_116h`).
  The LE's cabinet (coins 76-79, START 73, Action 70, tilt 81, slam 84, interlock 125), upper right flipper (14/24/9)
  and LEDs, without the T-Rex (no stepper or motor channel on node 9, so no mechs: no 64-68, jaw 20, mouth magnet
  19), the raptor pit's motor bank and lock (17, 16; 43-46) and the Helicoptor and Left Ramp Enter optos (30, 58).
  spike2.vbs's `jpark` case fits it as is. Guided Setup opens at boot, cursor on Language (`--coins 0 --start-at
  9999 --press 22:111:200 --press 25:109:200`); then 4 coins on 76 = 1 credit, START 73 -> GAME ON (33), the trough
  (1), Action 70 -> the auto plunger (2), BALL 1; none of the LE-only coils fire; 54-59 fps.
- **Jurassic Park's Home Edition** is `jpark_105e` (1.05.0, 2026-11-27, the owner's name; Stern's
  `jurassic_park_the_pin` card): another machine with its own program (JURASSIC PARK PIN), so its own entry, not a
  clone. An 800x480 LCD (`SPIKE2_INIT_LCD`, `spike2_800`); one playfield board (8) beside the CPU board; its own
  numbers: no coin switches (free play), START 66, Tilt Pendulum 68, no slam, interlock 124, flipper buttons 8/10
  (EOS 9/11, coils 3/4), no upper flipper; 9 coils (trough 1, auto plunger 2, control gate 5, T-Rex 7 - a coil, no
  mechs -, pops 8 and slings 10 one coil each, 3-bank reset 9), 79 switches (trough 6-1 = 16-21, shooter lane opto
  1), lights 1-98 and the topper's 200-226 (fitted). Bond 60th's kernel (0x5c2e70), not the others'. spike2.vbs's
  `jpark` case gives a set ending in `e` these numbers. A fresh NVRAM opens GAME SETUP (volume, a QR code): hold
  START 3 s (`--press 25:66:3000`). Then START 66 -> GAME ON (33), the trough (1; lptest `--react 1:21:0 --react
  1:1:1`: Trough 1 opens, not Trough 6 - with 16 opened the game fires the trough again and again); no Action
  Button, so the ball waits in the shooter lane until opto 1 opens (`--set 40:1:0`, a plunge by hand), then the
  flippers, slings, pops, gate, T-Rex and 3-bank fire, a drain (`--set 90:21:1`) ends the ball and the trough serves
  ball 2; 52-59 fps. Its lights are lamps since the library counts the different LEDs a table names, not its
  entries (2026-11-27, as Star Wars Home's): a table of pointers names device 77, an LED, 112 times and won
  before; the real one (0x582ae4) has 84 entries, one per LED (+12: device << 16 | number), its 83 LEDs 1-226.
- **Jurassic Park LE 1.15.0, custom assets MOD** is `jpark_115hc` (2026-12-24, a clone of `jpark_116h`): a copy of
  Stern's 1.15.0 card (2024-11-26; system 3.85.0, conagent 1.0.16, node firmware 1.19: 15 files, so 42 ROMs) with some
  of its videos swapped, named as upstream names Stern's Colored MODs (an LE's `hc`); `jpark_115h` is left for Stern's.
  The card's install index (`spk/index/jurassic_park_le-1_15_0.sidx`: each file's size and MD5) names its 578 files;
  all are Stern's but 213 videos in two scenes (`scene.assets/2.asset/*`, other sizes; the index's are 1.16's) and
  the program and `image.bin` (the index's sizes, other bytes: changed in place). Devices are 1.16's: the same
  switches, LED channels and node boards (1, 8, 9; 7 is the backbox speaker lights), the 21 coils on the same
  outputs; names in capitals, ACTION BUTTON is LOCKDOWN BUTTON. The older SDK has no coil-number table, so the coils
  take 1.16's by name. Root files and kernel are 1.16's; none of 1.16's service-menu files (`assets/nuk`).
  spike2.vbs's `jpark` case fits it. Harness (lptest, online service off, `--bank 17:44:45:1500 --tilt
  0:64:65:66:2000:0.5:0.05`): Guided Setup opens at boot (`--coins 0 --start-at 9999 --press 22:111:200 --press
  25:109:200`), attract; at power-on the T-Rex head runs Up to Mid and the raptor bank down (44) and up (45), no
  alert; 4 coins on 76, START 73 -> GAME ON (33), the T-Rex sweeps -35 / +70 / -35, the trough (1), LOCKDOWN 70 ->
  the auto plunger (2), BALL 1; the first hit on Target Motor Bank (43) lowers the bank; the head runs Up / Mid and
  stops on each; a drain -> bonus, BALL 2. Eight minutes of attract show no validation error. 42-53 fps.
- **Jurassic Park LE 1.16.0, director's cut MOD** is `jpark_116hc` (2026-12-27, a clone of `jpark_116h`): a custom
  version of Stern's 1.16.0 with changed videos. The card's install index (`spk/index/jurassic_park_le-1_16_0.sidx`)
  names its 618 files; all are Stern's 1.16.0 but 214 videos in two scenes (`scene.assets/2.asset/*`, the scenes the
  1.15.0 MOD changes; other sizes than the index's), `image.bin` and the program (other sizes too). The node firmware
  (1.33, 17 files), conagent, root files and kernel are Stern's: 44 ROMs. The program's device tables are 1.16's (the
  same switches, coils, LEDs and boards), so spike2.vbs's `jpark` case and a table made for 1.16 fit it. Harness
  beside `jpark_116h` on one build (lptest, online service off, `jpark_115hc`'s toys and presses): Guided Setup at
  boot, the power-on toys, 4 coins, START 73 -> GAME ON (33), the trough (1), LOCKDOWN 70 -> the auto plunger (2), the
  T-Rex sweep, the raptor bank, a drain -> bonus, BALL 2, with `jpark_116h`'s coil, lamp and switch changes; the
  changed videos show in attract (its background clip runs 34 s, Stern's 115 s), at the game's start and in the bonus.
  After setup, a game and a second start its NVRAM is `jpark_116h`'s byte for byte. 59 fps.
- **The LCD** is a 1360x768 `CORE_VIDEO` display (Bond's 800x480: `SPIKE2_INIT_LCD`, machine
  driver `spike2_800`, `spike2_pinmame_set_lcd()`) in 32-bit colour: read back from the GPU as b,g,r,x bytes (with
  `GL_EXT_read_format_bgra`, else red and blue swapped while the rows are flipped), the screen's own words, which
  libpinmame hands to a VPX that says it shows 32-bit frames as they are, and to any other as r,g,b bytes. Star Wars' 480x272 playfield LCD is display 1, below the LCD (`spike2_lcd_mini`, machine driver
  `spike2_mini`, `spike2_pinmame_mini_lcd()`), as are Stranger Things LE's 848x480 projector
  (`spike2_lcd_projector`) and the 1280x800 screen in The Mandalorian's topper (`spike2_lcd_topper`). ANGLE (`libEGL.dll`, `libGLESv2.dll`) is loaded
  from beside the PinMAME library, or from the directory `SPIKE2_ANGLE` names; on Linux
  `libEGL.so` and `libGLESv2.so` from beside it, else the system's (Mesa's). With the system's, the
  default display can be Mesa's software renderer (llvmpipe) on a PC with a GPU; so the EGL devices
  that are not software are tried first, one after the other, and the log lists them (`gl: EGL device
  N`). `SPIKE2_EGL_DEVICE=N` picks one, `=default` the default display.
- **The log**: under libpinmame the subsystem logs through PinMAME's own (VPX keeps it in
  `vpinball.log`) as "Spike 2: ...": the set it found, the boards, "the machine runs", the game's
  first LCD picture, frames and pictures at 1, 5, 15, 30 and 60 s, a stop, NVRAM. A machine
  started but showing no picture is the place to look.
- **Tables**: `scripts/spike2/spike2.vbs` is the system script, as `spike1.vbs` (cabinet switches
  by title, keys, DIPs). `Controller.SolMask(2) = 2` for levels; the lower flippers are 46/48 and
  their coils, Aerosmith's upper left flipper is coil 8, D&D's upper right coil 9. Mechs: the
  motors and steppers in board order, a board's motors before its steppers (until 2026-11-15 all
  motors came first: fitting D&D's topper would have moved its dragon to 1 and 2) - D&D's dragon is
  mech 0 (left/right) and 1 (up/down), its topper chest's lid 2 (the library's: the lid's place, 0 at
  Topper Teeth / Mouth, 500 shut, 1000 at Topper Gold, which `spike2.vbs`'s `Spike2Chest.Position`
  follows; with `SPIKE2_TOYS=0` mech 2 is the drive, -1 toward Teeth, +1 toward Gold, and
  `spike2.vbs` moves the lid itself, 0.3 s shut to open, and sets Teeth 232, Closed 233 - 1.10 on -
  and Gold 231 as it reaches them, Closed held while the lid stands shut, a lid stopped near shut
  snapping to it). The topper is drawn in VPX's Topper window by our PinTopper plugin,
  `src/vpx-topper`, from photographs and a layout beside the table); JP's
  T-Rex mech 0 (the head's place, the library's: 0 Up, 500 Mid, 1000 Down; with `SPIKE2_TOYS=0` the
  tilt channel's drive: -1 up, +1 down, 0), 1 (the sweep's position, a
  running total in steps) and 2 the raptor bank's (the library's, degrees: Motor 1 / Down 0, Motor 2 /
  Up 180, 1.5 s a move; the game runs Motor-Raptor Pit, 17, with one 0x41 rule a move, 10 s at most,
  until the place's switch closes, and none with Motor 1 made at power-on); Rush's Drum Clock mech 0 and its lift ramp 1 (node 10's steppers, in
  steps from home); Godzilla's mech 0 the building (node 10's stepper 0, in steps from Building Down;
  the game raises it to the axis' end, 8250, and backs off to 8100 once Building Up, 55 - closed by
  the library at the axis' end, 8250 and up - is made). **Motor toys the library moves** (2026-12-09): on a board's motor channel,
  Iron Maiden's lock ramp and diverter, Batman 66's crane and turntable, Elvira's crypt, house
  diverter, house ramp and turret, JAWS' shark fin, Jurassic Park's T-Rex head, D&D's topper chest,
  John Wick's car, The Mandalorian's mini playfield, X-Men's topper, and Star Wars' fork ramp and
  R2-D2 and Deadpool's topper (these three on a channel set up with
  no ends: the toy is found by the input its first run goes to); on a coil that turns them one way
  while it is on, JAWS' shark (Shark Motor Up/Down), Godzilla's shield (Shield Motor), Led
  Zeppelin's Electric Magic, Avengers' disc scoop (Motor-Disc Up/Down), X-Men's Sentinel head
  (Sentinel Motor), Jurassic Park's raptor bank (Motor-Raptor Pit), Metallica's grave marker,
  Venom's 180 scoop and Rush's topper drum; on LED lines as an H-bridge (an enable, if any, and a line
  each way; both off is
  the brake), Guardians' Orb and Groot's jaw, Aerosmith's toy box (one way round), Stranger
  Things' screen ramp and The Munsters' topper clock (one line, one way). The library moves each while
  its channel drives (not while the board
  settles: a cam's or Geneva drive's dwell), its coil is on or its lines drive, sets its switches as
  it passes them - the game's own order and senses, from its tables - and its mech is its place: 0
  at A (the first place) to 1000 at B, or a one-way toy's 0-359 degrees, its places evenly round
  (`toy_rules` in `spike2_devices.cpp`: times chosen, inside each game's limits). Mechs: the board's
  motors and steppers first, then the coil and LED-line toys in that order, and a topper's (nodes 12 and
  up) after all of these, so that fitting one moves no number in use (JAWS: 0 the fin, 1 the
  shark; Godzilla: 0 the building, 1 the shield; Jurassic Park: 2 the raptor bank; Guardians: 0 the
  Orb, 1 Groot's jaw) - a mech number a toy takes is no longer a motor LED's level (below); a set's device list (above) has
  each toy's mech, switches and places. Not moved:
  TMNT's pizza disc and the Mandalorian's Razor Crest (no switches). A table only animates these and
  closes none of their switches; `SPIKE2_TOYS=0`
  leaves them to the table as before (mech: the drive), `SPIKE2_TOYS_AT=<0-1>` starts every toy
  there (tests). Without that: Iron Maiden's mech 0 the lock ramp's drive (-1 toward CPU Unload, +1 toward
  Load) and 1 the diverter's (-1 toward Down, +1 toward Up); Batman 66's mech 0 the crane's (node 9's
  motor channel 1, set up with Crane Pos. #1 Home 59 and #6 Away 54: -1 toward Home, +1 toward Away)
  and 1 the turntable's (channel 2, Turntable Pos. #1 Home 64 and #3 Away 66) - at power-on the game
  homes both and stops each on its switch (lptest `--axis`), and runs through Pos. #2 (65) on the way;
  the turntable's Motor Location (63) is its lock switch: with it and a position switch made at
  power-on the game trusts that position, and a closing of 63 while the board settles after an
  arrival (1.25 s) makes the game stop the board (harness, 2026-12-09) - a table closes 63 just after
  each arrival and keeps it closed at rest;
  Elvira's House of Horrors' node 9 runs four (channels 0-3, mechs 0-3): the crypt, two drive lines
  (-1 toward Crypt Motor Sw 1, 77, +1 toward Sw 3, 79; at power-on the game homes it to 77, then
  parks it on Sw 2, 78), and three that turn one way only, +1 while they run - the house diverter
  (1), the house ramp (2) and the turret (3): before each run the game names the switch it stops on
  (power-on: Diverter Down 53 then Up 52, Ramp Down 50, Turret Opto 4 60; at a game's start the
  turret round to Opto 1, 57, and on to 60), so a table turns the toy while its mech is +1 and
  closes the switches as it passes them (lptest `--axis` with the switches repeated along the
  track). The house ramp is the other way round: the game wants its Up (49) / Down (50) OPEN at
  the place (its position table asks for "open", and its inputs carry 0x80), so a table keeps both
  closed while the ramp moves and opens the one it reaches; JAWS'
  mech 0 the shark fin's (node 9's motor channel 0, set up with Shark Position 1 (55) as A and Shark Position
  7 (61) as B: -1 toward 1, +1 toward 7) - about 10 s after power-on the game runs it to 7 and back to 4 (58),
  and with no position switch answering it gives up after 24 s; a motor LED (Deadpool's disco ball, 1; The Beatles' record, Motor A0 / A1 at 1 and 2;
  Guardians of the Galaxy's Orb, 1-3, and Groot's jaw, 5-7: Enable, Control 1, Control 2, as the Motor Reference numbers them, levels 0-255;
  Stranger Things' screen ramp, Motor A Control 1A up and 2A down, levels, at 1 and 2) where
  the boards run none at that number. Foo Fighters' Overlord fork is two coils and a switch, no
  motor: FORK RELEASE (14) lets it up as a ball reaches the OVERLORD OPTO (50) when a capture is
  ready - within 20 ms, so it rises behind the ball - FORK DOWN (13) lets the ball go (11 s later
  in the harness), and OVERLORD FORK UP (52) is closed while it is up; the game puts it down at
  power-on and at each game's start. OVERLORD HIT (19) answers a hit on the OVERLORD HIT TARGET
  (51); the OVERLORD MAGNET (17) pulses as a ball arrives (lptest `--react 14:52:1 --react 13:52:0`,
  2026-11-14). The Pro (`ff_104`) runs the same fork the same way (RELEASE 7 ms after opto 50 with
  the capture lit, DOWN 11 s later) and has no magnet or hit coil; its program is its own, the
  other 42 ROMs the LE's, and it lacks the LE's upper playfield and outlane up post (10).
  Teenage Mutant Ninja Turtles' pizza disc runs from two motor LED lines numbered as
  lamps, SPIN DISC CW 143 and CCW 144: a table reads them as lamps (levels). (A host's
  `PinmameGetMech` reads them whatever `HandleMechanics` says, but for a mech the table set up
  itself with it at 0 - lptest `--mechs N` prints them.) A motor LED with a lamp's number (Star Wars' fork ramp motor: enable,
  forward and backward at 191-193; John Wick's car: Car Motor Enable, Control 1A and 2A at 588-590,
  between Car Motor Home 45 and Away 44) is that lamp. **Black Knight: Sword of Rage's flail** is node
  9's motor channel 0 with no ends: `51 00 00 00 00 ... 04 03 1f 00 20` (its lines Flail Motor A1 / A0
  at bytes 8 and 9, Flail Power Minimum 32 at byte 12). Its Go's target is a switch, as every channel's:
  `55 00 4b00 28 0d03 00` sends it to Flail Motor Opto 1 (node 9 input 11, switch 53) at power 40 ("Flail
  Power Seek") with a countdown of 781 ms; opto 2 is input 12 (54). The game (LE and Pro 1.19 send the
  same; its class FlailMotorBeta, read in the Pro's program from 0x39fa0) parks it in opto 1 at power-on; at a game's start
  it sets opto 1 up as the watch input and spins it toward A, `53 00 5a 00 5b01` (power 90, "Flail
  Power at Flippers"; "Away" spins toward B), then 5 s later at 20 % (`53 00 20 00 0000`, the minimum,
  no countdown) and parks it again (`...00 4b00 28 0d03 04`). Every countdown is 31250 / power ms -
  FLAIL MOTOR STALL TIMEOUT (200 / 250 / 350) x 125 / power, 0x3a430. It reads only the status: a 0x20
  arriving at a target counts an arrival for that switch, a 0x40 on a run with a target a miss (three
  misses mark the switch bad, two arrivals in a row clear it: `flail_motor_errors`, 0x626bc4), and a
  0x40 while it spins (a stall) stops it and parks it in opto 1 at its seek power with no countdown;
  each start clears those bits (the game takes a change in them as news). The board turns the flail
  itself here and closes the optos as a flag on the shaft passes them (`motor_find_optos`: the switches
  named "<the drive lines' name> OPTO k" on its board): two tabs half a turn apart, a 12 degree window,
  the optos 90 degrees apart, and a turn in 31250 / power ms (490 rpm at full power) - none of it
  readable (the node firmware is encrypted), so chosen to fit the game: a watch closing every half turn
  leaves the stall countdown 2x to spare at its default (1.6x at 200), and a seek reaches either opto
  within half a turn. The twin flail matches: its table draws it repeating every half turn, level
  (open) in opto 1, a mace hanging in the lane in opto 2. A stopped flail rests in the middle of the
  opto's window. **Mech 0 is the flail's angle**, 0-359 degrees: 0 at rest in opto 1; the spin toward A
  counts it down (a table draws rotx = -angle: the lower mace toward the flippers). Harness, Pro and LE: power-on park arrives (counter 00 01), the game's spin closes opto 1
  every ~170 ms with no stall, the park after it arrives (00 02); no 0x40 in a game's start. Before
  (2f454cdf) the board never answered 0x20 or 0x40, so the game saw neither; with the countdown but
  no optos every park is a miss and every spin stalls at once into the game's stall recovery. The
  service menu's Flail Motor Test (Diagnostics, B.K., FLAIL; + steps it) names the states: OPEN in opto
  1, CLOSED in opto 2 (`55 00 4c00 28 0d03 04`), SPINNING TOWARDS (0x53, power 90) and AWAY (0x54, 125,
  "Flail Power Away"), then both at 75 / 50 / 25 % (power 32 at least); harness: every step as asked,
  no stall, counters opto 1 00 02, opto 2 00 01.
  The Mandalorian's game numbers both its
  upper playfield pinnode's motors 173 and 174 (RAZOR_CREST FORWARD and BACKWARD on channels 32-33,
  MINI PF CW and CCW on 34-35): lamp 173's level is MINI PF CW's and its on/off bit either line's,
  174 the same, so a table cannot yet tell the two motors apart. D&D keeps
  three balls in its dragon's hold (Dragon Hold 1-3, 44-46; Hold 1 is the release end, the
  Dragon VUK lets them out) and five in its trough (Trough 1-5; Trough 6, switch 15, empty):
  with the hold empty, attract fires Trough + Diverter, then the Auto Plunger, every ~8.3 s to
  load it; with four in the hold, attract lets one out with the Dragon VUK every ~6 s (harness,
  2026-11-13; found by PAD, Pinball Asset Decryptor, MIT, (c) 2026 David Vanderburgh). START
  starts a game only with all eight there: 5 + 3 clears the game-over bit and the score at
  once (harness and lptest, read through the memory map, 2026-11-14); 3 in the trough + 3 in
  the hold, or 6 + an empty hold, sets the player count to 1 and nothing more (game over stays
  set) - the coils that follow have a ball search's pattern (each coil in turn, again every
  ~15 s), and an earlier lptest took them for a game. So a D&D table starts with 5 in the trough and
  3 in the hold, from Hold 1 (attract quiet, START = character select). lptest: `--set 0:15:0
  --set 0:44:1 --set 0:45:1 --set 0:46:1`; the harness: `--balls 5` and `--switch "0:Dragon Hold
  1:999000"` for each of Hold 1-3. Until then every D&D lptest took coins only. The loader
  (and any ball reaching Top Right Orbit, 80, while the hold is short) holds the Diverter (13) and
  drops it the moment the ball leaves 80; the diverter is at the top left, a whole arch on, so a
  table must keep it across the orbit until the ball is past (lock lane 48, Left Orbit 77) or the
  lock never reloads after Town Celebration and the game serves a ball every ~8.3 s for good
  (VPX 2026-11-18).
  The Pro is `dnd_111` (1.11.0, 2026-11-27; Stern's `dungeons_and_dragons_pro` card: its own program
  and conagent; the node firmware 1.41, root files and kernel are the LE 1.11.0's). The LE's cabinet
  numbers, upper right flipper (14; EOS 24; coil 9) and QR scanner board, without the dragon's lock
  (Dragon Hold 1-4 and Stack, 44-48; the Diverter, 13), the Dragon VUK (12), the Dungeon (coil 16,
  optos 56, 57) and the dragon's steppers (node 10); a Dragon Up Down coil (19) instead. Its program
  has the treasure chest topper (node 12) as the LE's does, and it is fitted: lamps to 343, its lid
  mech 0. spike2.vbs's `dnd` case fits it as is. With no
  dragon hold, six balls in the trough are all of them: START starts a game. lptest: Guided Setup takes
  Minus, Select (`--press 16:1011:200 --press 19:1009:200`); four coins on 96 = a credit, START 93 =
  GAME ON (33) and the trough (1), the next ball ~6 s after a drain; flippers 3, 4, 9, slings 5, 6 and
  the dragon (19) fire in play, 33 goes off at each drain and nothing fires after the game; 57-58 fps.
  Balls are the table's to move. Star Wars' mini LCD is PinMAME's display 1. The Pro is `swars_131` (1.31.0, 2026-11-27; Stern's `star_wars_pro` card: its own program
  and conagent, STAR WARS PRO; the other 42 ROMs, root files and kernel are the LE 1.31.0's). The LE's
  cabinet numbers, two flippers and the mini LCD (it draws 480x272 on /dev/fb2 as the LE does), on
  boards 1, 8, 9 and 10: no Back Panel (node 11), so no accelerator (magnets 26-29, optos 64-67); no
  Fork Ramp (61-63, its motor 191-193: no mech), Outlane Gate (18), Diverter (20) or Death Star (coil
  11 is a Double Post; lights 167-169). It adds Left Loop Enter (37) and a flasher behind the Death
  Star (182); Tatooine and Endor swap numbers (27-30, 32-35); the C-3PO topper's head is 36, 37 (the
  LE's 40, 41; solenoids 54 and 55 on both). Lamps to 190, the topper's to 584. spike2.vbs's `swars` case fits it as is. lptest: Guided Setup ~24 s in,
  Minus, Select (`--press 30:111:200 --press 33:109:200`); four coins on 76 = a credit, START 73 =
  GAME ON (33) and the trough (1); flippers, slings, the top sling and pops fire in play, 33 goes off
  at each drain and nothing fires after the game; ~40 fps. A busy I: (set builds) can stall the boot
  for minutes: start the coins late (the harness keeps wall-clock time). The Home Edition is
  `swars_110e` (1.10.0, 2026-11-27, named by the owner; Stern's `star_wars_elg` card, "Star Wars Home"):
  a model of its own, so its own `CORE_GAMEDEFNV` (no file but the root files is the LE's; the kernel is
  James Bond 60th's). One node board (node 8, Core) runs the playfield and the cabinet: free play, no coin
  switches, slam or Action Button; START 56, tilt 58, flipper buttons 8 and 10 (EOS 9, 11); 9 coils, 72
  switches, Light References 1-98; the R2-D2 topper (node 12) optional, fitted; one 800x480 LCD
  (`spike2_lcd800`, `spike2_800`). spike2.vbs's `swars` case takes these for a set ending in e. lptest:
  Game Setup at boot (`--press 20:56:4000`: hold START to skip it); START 56 = GAME ON (33) and the trough
  (1, Trough 1 = 21; shooter lane opto 1, auto plunger 2); flippers 3, 4, slings 5, pops 7, 8 and the
  gates 10 fire in play, 33 goes off at each drain, nothing after the game; 58-59 fps. Its LED numbers
  come from the table that names the most different LEDs (`find_tables()`): a 114-entry table of code
  pointers (0x004bxxxx, read as LED 75 in every entry) had more entries on an LED than the real
  87-entry one, and won until 2026-11-27: the Home's lamps were dark. The other titles' tables are
  the same either way.
  Iron Maiden's sets: the LE 1.18.0 `iron_118h`; 1.17.0 `iron_117h` (2026-11-27; IRON MAIDEN PRE/LE: 1.18's switches,
  coils, boards and motor channels, node firmware files of the same names, 1.33, but other contents; its tables list
  the six motor lines, node 9 56-61, as unnumbered drivers, where 1.18 has LEDs 1-3, 5-7; the builder tells it from
  1.18 by `game`'s size alone) and the Pro `iron_118` (Stern's `iron_maiden_pro` card: its own program, conagent,
  image.bin and 20 LCD scenes, IRON MAIDEN PRO; the rest is the LE 1.18.0's). The Pro has the LE's cabinet (coins
  76-79, START 73, Action 70, tilt 81, slam 84, interlock 124) and both upper flippers (13/23/8, 14/24/9), without the
  WS2812 board (node 10: no Intelligent Domes, 180-215), the Sarcophagus ramp and the diverter (no motors, so no
  mechs; no 15, 20, 62-67), the Tomb Lock Gate (16), the Top Eject (18, 48) and the lock switches (40-42); a
  Clairvoyant Orb Flash (174) for the Orb's RGB (32-34); lamps to 174. spike2.vbs's `iron` case fits it as is. Both
  open Guided Setup at boot, cursor on Language (`--coins 0 --start-at 9999 --press 20:111:200 --press 23:109:200`);
  then 4 coins on 76 = 1 credit, START 73 -> GAME ON (33), the trough (1), Action 70 -> the auto plunger (2), BALL 1;
  the Pro fires none of the LE-only coils; 57-59 fps.
  The Beastie Boys MOD of Iron Maiden 1.16.0 is `beastie_116h` (LE, a clone of `iron_118h`) and `beastie_116` (Pro,
  a clone of `iron_118`) (2026-12-24): modified cards of Stern's 1.16.0 (system 2.7.0, conagent 1.0.16, node firmware
  1.19: 15 files, so 42 ROMs). A retheme gets a name of its own, as upstream's MODs do: several may share one base
  version. Each card's install index (`spk/index/iron_maiden_le-1_16_0.sidx`, `iron_maiden_pro-1_16_0.sidx`) names its
  418 files; all are Stern's but LCD files in three scenes (LE 217, Pro 211 of other sizes; 20 and 16 more of the
  same size) and the program and `image.bin` (the index's sizes, other bytes: changed in place; the program's text
  names the MOD's modes). Devices are 1.18's (the LE `iron_118h`'s switches, LED channels, coils, motor channels and
  boards 1, 8, 9, 10; the Pro `iron_118`'s, boards 1, 8, 9); names in capitals, the Action Button is LOCKDOWN BUTTON.
  The older SDK has no coil-number table, so the coils take 1.18's by name. Root files and kernel are 1.18's. The
  builder picks a row by game folder and sizes, and the MOD's `game` keeps Stern's 1.16.0 size: Stern's own 1.16.0
  card would be taken for the MOD and stopped at the CRC check (a row for it needs a pick by CRC). spike2.vbs's
  `beastie` case is `iron`'s.
  The year is the MOD's (2026, the cards'), as for the other MODs. Harness (lptest, online service off; the LE's
  toys `--axis 0:2400:0.04:0.4375:62@0,65@0.4375,64@0.6875,63@1 --axis 1:600:0.06:0:67@0,66@1`): Guided Setup at boot
  with 1.18's presses; at power-on the lock ramp runs to CPU Unload (62), then to Load (63), the diverter stays Down
  (67); 4 coins on 76, START 73 -> GAME ON (33), the ramp to Flat, the trough (1), LOCKDOWN 70 -> the auto plunger (2),
  BALL 1 with the MOD's song select, videos and music; captive-ball hits (39) shake (7) and raise the diverter; a
  drain -> bonus, BALL 2. The Pro the same without the LE's toys and coils. Eight minutes of attract show no
  validation error. 56-59 fps.
  Guardians of the Galaxy: its motors are
  bare lines (a table reads `GetMech(5)`, Enable, then 6 and 7: Control 1 alone Away, Control 2 alone
  Home; 1-3 for the Orb), and a table closes Home and Away itself; every insert is an RGB LED, three
  channels from its red number. The game drops the Center Drop Target at boot and raises it (11) at a
  game's start, and arms a board rule that fires the Kickback (24) from its opto (36) in play.
  The Pro is `gotg_115` (1.15.0, 2026-11-27; Stern's card `guardians-1_15_0`, game folder `guardians`:
  its own program and conagent - the Premium and the LE run `guardians_le`; the other 42 ROMs, root
  files and kernel are the LE 1.15.0's). The LE's cabinet numbers, two flippers, Groot's Trough (42-45)
  and the Kickback, on boards 1, 8 and 9 only: no nodes 10 and 11, so single-colour inserts numbered
  anew (lamps to 169), no Left and Right Magnets (19, 22; a Top Magnet, 21), no Rocket Raccoon (25),
  no spinners (34, 54), no Orb Home and Away (51, 52). The motors are the LE's lines, 1-3 and 5-7, on
  node 8. spike2.vbs's `gotg`
  case fits it as is. lptest: Guided Setup ~16 s in, Minus, Select (`--press 18:111:200 --press
  21:109:200`); four coins on 90 = a credit, START 84 = GAME ON (33) and the trough (1), the next ball
  ~2 s after a drain; flippers, slings, pops, the drop target and the Kickback fire in play, 33 goes
  off at each drain and nothing fires after the game; 59 fps.
  Rush LE (`rush_119h`; the numbers the game's own device tables give, `spike2boot --list`): the side
  scoop has two holes and holds two
  balls: Lower Side Scoop (41) the first, the Side Scoop Opto (40) a second; the game empties it
  with the Side Scoop coil (20, out of the mouth) or the Trough Lock (18, out of the lower hole):
  in the harness a ball held on 41 got 20 in one game state and 18, once a second, in another. The
  Time Machine shot is counted on the Lift Ramp Opto (56); the Magnet (24) catches only in some
  states; the Main Scoop (39) is ejected by 19, the VUK (55) by 22. The Lockdown Button (70) fires
  the Auto Plunger (2). In attract mode and a plain game the two steppers (Drum Clock, Lift Ramp)
  move only a few steps from home.
  Teenage Mutant Ninja Turtles: what the game
  wants of a table (harness, the game's own ball-device table at 0x60d5e4): its Glider Lock Opto (58,
  the title's only active-high switch) reads closed while the glider is empty - open at rest it
  shows "GLIDER LOCK DEVICE MALFUNCTION"; the Van (Premium/LE) keeps three balls at rest, which the
  game loads itself in attract (trough, auto plunger, right ramp, Ramp Right Exit 56, Van Diverter
  20, Van Enter Opto 57: no switch inside the van, a count kept in NVRAM; the Van Door 16 spills
  them, and with a count of 0 it opens 2 s at power-up to empty the van); without that path it feeds
  a ball every 8.3 s for ever. The Upper Lock (46-48, coil 10) is the Pizza Parlor's, the Lower Lock
  (29-30, coil 9) the LAIR lane's. It wants eight balls (the Premium/LE's, also its maximum; Trough
  Jam 21 counts as a seventh trough ball). A START that finds fewer runs "LOCATING PINBALLS" (~20 s,
  that START spent) and stores the count it found; from then on the service menu shows a tech alert,
  "N : Ball(s) Missing", worked out live as eight less that count. Finding more at power-up, it stores
  the higher count within seconds. So a table has eight balls (five in the trough, three in the
  van) and keeps the van's balls across sessions as the NVRAM does. The skill shot starts at the
  plunge; the Lockdown Button (80) makes the game fire the auto plunger (coil 2). core.vbs has a
  `SolAutoPlunger(p, e)` of its own, so a table's callback for that coil needs another name.
  The Pro is `tmnt_159` (1.59.0, 2026-11-27; Stern's `turtles_pro` card: its own program and conagent,
  TMNT PRO; the node firmware 1.33, root files and kernel are the LE 1.59.0's). The LE's cabinet
  numbers, upper left flipper (13; EOS 23; coil 8) and boards, without the Van (16, 20, 57), the glider
  (servo 23, Glider Lock Opto 58), Krang (14), the Spin Disc's motor lines (143, 144) and Lower Lock 2
  (30); its own Pizza Motor (14), Van Post (20), Ramp Lock (23) and Ramp Stopper CB (100, active high);
  the turtle inserts 72-75 in another order, the Training inserts at 182 and 184. It wants six balls,
  all in the trough: the harness's full trough (the default) starts a game, five run LOCATING PINBALLS.
  spike2.vbs's `tmnt` case fits it as is. lptest: the LE's Guided Setup recipe; four coins on 86 = a
  credit, START 83 = GAME ON (33) and the trough (1); flippers 3, 4 and 8 fire; 59 fps. No Pro table
  yet.
  Avengers: Infinity Quest (`aiq_110h`, 1.10.0: one program for the Premium and the LE; it calls
  itself AVENGERS: INFINITY QUEST PRE/LE). What the
  game wants of a table (harness, 2026-11-19): no motor channels or steppers, so no mechs. The Strange
  Motor (14) is a plain driver cranking Doctor Strange's disc between Disc Scoop Down (87) and Up (86): at
  power-on it runs to Up, at a game's start to Down, stopping on the switch it wants (lptest `--bank
  14:86:87:750`, now with `SPIKE2_TOYS=0`). The library turns it (mech 0, degrees: Down 0, Up 180; 0.4 s a
  move): the game holds the coil on with a long fire re-sent every 250 ms and counts an arrival once the
  switch it wants was open and then closed for 10 of its polls, giving up after 468 polls (each at least
  1 ms) - from Down it runs to Up, from Up or neither made to Down (harness 2026-12-09); up, the portal under the disc is open to the subway. A ball at Subway Lock 1 (47) makes
  the Subway Lock coil (16) pulse about every 1.6 s (on ~1 s), walking it past the windows (48, 49) to the
  Subway VUK (33), which coil 9 empties 2 s after a ball arrives. A ball at Tower Opto 1 (36) fires the
  Tower Magnet (13) within 20 ms, held 3-5 s; the Up Post Left (12) is at the tower's foot. The disc spins
  freely on node 8's angle sensor (inputs 40-51: switches 88-97 the angle's bits, 99 the board's
  threshold), as Bond's wheel: the game sends `61 28 0f 00` to node 8 (base 40, threshold 15) and, for
  two turns set on 88-97 in 2 s (lptest `--set`), read it 36 times, scored the spin, spelled STRANGE,
  opened the portal and cranked the disc up. A fresh NVRAM opens Guided Setup ~11 s in; on a set in
  the host's cache the game opens its Language list by itself ~2 s later (not on a cold first boot):
  then Select (English), Minus (wraps to Save & Exit), Select (`--press 16:109:200 --press 19:111:200
  --press 22:109:200`).
  1.12.0 (`aiq_112h`, 2026-11-24, a clone of `aiq_110h` as King Kong's 1.00.0 is of 0.97.0): its own program
  and conagent, node firmware 1.42, the same 315 switches, coils and LEDs and boards (`spike2boot --list`, both
  sets), root files and kernel; the boot screen says V1.12.0; the spin, STRANGE, the portal and the disc crank
  as on 1.10 (lptest).
  The Pro is `aiq_112` (1.12.0, 2026-11-26; Stern's `avengers_infinity_pro` card: its own program and
  conagent, AVENGERS: INFINITY QUEST PRO; the node firmware 1.42, root files and kernel are the LE
  1.12.0's). The LE's cabinet numbers, upper left flipper (13; EOS 23; coil 8), tower, Doctor Strange's
  disc on the angle sensor (88-99) and lamps to 215, without the subway (Subway Lock 16, Subway VUK 9,
  optos 46-49), the Strange Motor (14) and Disc Scoop Up and Down (86, 87), the Loop Ramp Exit (32) and
  eight LEDs (Center and Right Subway, Glove Spotlight, Disc Flash); switch 33 is the Antman Target, 60
  the Captive Ball Rollover, 61 the Right Spinner; boards 1, 8, 9. spike2.vbs's `aiq` case fits it as
  is. lptest: on a fresh NVRAM the language list does not open by itself; Minus, Select (`--press
  16:111:200 --press 19:109:200`) saves Guided Setup in English. Four coins on 76 = a credit, START 73 =
  GAME ON (33) and the trough (1); flippers 3, 4, 8, slings 5, 6 and pops 18-20 fire in play, 33 goes
  off at each drain and nothing fires after the game; 57-58 fps. No Pro table yet.
  The Munsters (`munsters_128`, the Pro's 1.28.0: it calls itself MUNSTERS PRO). What the game wants
  of a table (harness, 2026-11-19): six balls,
  boards 1, 8 and 9 (the QR scanner, 4, is optional, as is the Raven topper, 12, which is fitted), no
  motor channels or steppers, so no mechs but the topper's clock. Spot's Trap Door (15) is a held coil:
  Spot pops up (the door open, the ball can go up his ramp to the Spot Opto, 68) at a game's start and
  while a ball is plunged. The Up Post (13) is held ~3 s as a ball leaves the shooter lane. The Herman
  Opto (45) sees the lane in front of Herman: after Herman shots the game turns his Magnet (16) on, and
  once the opto stays closed (a ball held there) it serves and launches a second ball, Herman
  Multiball; with it open the magnet lets go after ~8 s. So a table closes 45 while a ball is
  anywhere in that lane, and 29 while one sits in the Dragula kickback's cup (Dragula Kicker, 17,
  fires ~20 s later in lptest). The Grandpa Eject (59, coil 14) is a plain scoop. A fresh NVRAM opens
  Guided Setup (after the attract starts; the 1001+ recipe: door open, Minus, Select). The Lockdown
  Button (90) is on the lockbar key and both magna saves.
  The LE is `munsters_128h` (2026-11-26; Stern's `munsters_le` card, which the Premium runs too: it calls
  itself MUNSTERS PRE/LE).
  Its own program, conagent, image.bin and 56 LCD scenes; node firmware, root files and kernel are the
  Pro's. The Pro's playfield plus a lower playfield - flippers (coils 8, 9) on the flipper buttons'
  second leaves (13, 14: spike2.vbs closes them with the flipper keys for an h set only), a trough (28;
  84-86) and VUK (27; 81), orbits 79-80, ramp 82, the machine target 83, two digits (lamps 129-143) -
  and Herman's 2-bank targets (43-44) and motor up/down switches (46-47; no motor drive in its tables,
  and nothing moved in lptest). Lamps to 177, boards as the Pro's. lptest: the same Guided Setup recipe,
  coins, START = GAME ON and the trough; 13 and 14 fire coils 8 and 9. Idle with its lower trough
  empty it pulses 28 and 27 once. No LE table yet.
  John Wick (`jw_102h`: one program for the Premium and the LE, JOHN WICK PRE/LE: the top diverter to
  the stacked lock, the crate with its lid, the dance floor drop target and the moving car, no Pro car
  bash coil). What the game wants (harness, 2026-11-19): the Drop Target Opto (69) closed while the target is down (with
  it the other way round the game resets and trips it for ever); the Crate (32) bashes open the
  crate diverter (8, held ~10 s); a ball on Lock 1 (54) unlit holds the Lock Post (20) on, which
  lets the balls out; car hits are the Car Front (40) and Car Back (42, active high) optos ("CAR
  EXTENDED"). The car is node 9's motor channel 0 (set up `00 44 43`: A Car Motor Home, B Away; its
  lines are the Car Motor ones): at power-on the game homes it (`53 00 fa 14 d007`, 2 s at most), and
  the library moves it - mech 0 its place, 0 Home to 1000 Away - so a table closes neither switch. core.vbs
  has a `SolDiverter(d, s, e)` of its own, so a table's callback for the diverter needs another name.
  John Wick's Pro is `jw_102` (1.02.0, 2026-11-27; Stern's `john_wick_pro` card: its own program, conagent, image files
  and 49 LCD scenes; it calls itself JOHN WICK PRO; the rest is the LE's). The LE's cabinet (coins 96-99, START 93,
  Lockdown 90, tilt 101, slam 104; the CPU board 1001-1024, so Guided Setup takes 1011 / 1009) and two flippers, without
  the moving car (no Car Motor lines 588-590, Home / Away 45, 44, Car Front / Hold Optos 40, 41: no mechs) - a car bash
  coil instead (Car, 13; 42 the Car Hit Opto) - and without the crate (8), marker (9), drop target (14, 15; 69),
  diverter (19), lock post and lock (20; 54-56) and the Lower Left Spotlight (160); lamps to 181. spike2.vbs's `jw` case
  fits it as is. Guided Setup opens at boot, cursor on Language (`--coins 0 --start-at 9999 --press 26:1011:200 --press
  29:1009:200`); then 4 coins on 96 = 1 credit, START 93 -> GAME ON (33), the trough (1) some 9 s later, Lockdown 90 ->
  the auto plunger (2), BALL 1; no LE-only coil fires; 41-51 fps with I: shared.
  Black Knight: Sword of Rage (`bksor_119h`, LE 1.19.0: one program for the Premium and the LE, BLACK
  KNIGHT SWORD OF RAGE LE) numbers its cabinet as Foo Fighters but the slam tilt (113) and the coin door
  interlock (1025: Guided Setup is `--press 30:-1025:12000 --press 33:1011:200 --press 36:1009:200`).
  The upper right flipper has its own coil (9); the shield diverter is 22, its opto 58; the flail is
  mech 0 (above). What the game wants (harness, 2026-11-26): at START it pulses the shield (22) four
  times, ~0.25 s each, whatever 58 does; a Shield Target (59) hit holds it ~23 s; with 58 closed while
  22 is on it lets it go once, the other way round it lowers it twice more - so a table closes 58
  while 22 is on (a guess to check in play). core.vbs has a `SolMagnet(m, e)` of its own, so a table's
  callback for the magnet needs another name.
  **Its topper** (both models; node 12, a coil4node, fitted since 2026-12-30) is a knight's head on two
  hobby servos without position switches. The game sets the board's PWM up for them once (0x42: 50 Hz,
  1280 steps a period) and then sends each place as an ordinary coil fire whose power is the place, again
  every 10 s or so: Head Up/Down (36, solenoid 54) 45 up, 85 centre, 114 down, Head Left/Right (37,
  solenoid 55) 74 left, 93 centre, 112 right, of 255 - so the solenoids' levels are the head's place, not
  a coil's strength, and 0 with the coin door open means "stay". Its lights: Flame Panel 200, Face 201-203
  (R, G, B), Left and Right Eye 207, 208, Left Side 210-212, Right Side 213-215. The head nods and the
  face glows with the Black Knight's speech, and it looks to the side of the shot made (Left Orbit left;
  Right Orbit, Shield Target right; Center Target up). There is no "topper installed" setting: the game
  finds the board, and then has four topper adjustments, the BK TOPPER MOTOR TEST (Diagnostics > B.K. >
  B.K.) and a few more spoken lines; no rule asks for it.
  The Pro is `bksor_119` (1.19.0, 2026-11-26; Stern's `sword_of_rage_pro` card: its own program,
  conagent, image.bin and 14 LCD scenes; it calls itself BLACK KNIGHT SWORD OF RAGE PRO and stops on a
  Premium or LE). The LE's cabinet numbers, boards and flail (mech 0: 75 at power-on, home and back at a
  game's start), without the upper playfield (no upper flipper - button 14, EOS 24, coil 9 - and no U/P
  lock, 17 and 80-85), the left 1-bank drop (41, coil 16) and the inline drop reset switch (42); a Castle
  Spinner (44) instead. Lamps to 172, the topper's to 215. lptest: the LE's Guided Setup recipe; four coins on
  106 = CREDITS 1, START 103 = GAME ON (33), the trough (1) and the shield's four pulses (22). spike2.vbs leaves the
  Pro's swURFlip at 0.
  Elvira's House of Horrors (`ehoh_113h`, 1.13.0) has no table yet. One program serves every model
  (folder elvira3: the Premium and the LE, the Blood Red Kiss LE with its own attract and splash
  scenes, the 40th Anniversary's attract; there is no Pro); with the blank cabinet record it boots
  as ELVIRA'S HOUSE OF HORRORS PRE (an LE or SLE record, harness `--model I0`/`I3`, changes nothing
  there). A fresh NVRAM opens Guided Setup about 20 s in (the 1001+ recipe: door open, Minus,
  Select). Cabinet: Foo Fighters' numbers, the Lockdown Button 100; coil 7 is the shaker motor.
  What a table needs besides the switches, coils and lamps: the four motor toys above shown from mechs
  0-3 (the library moves them and closes their switches), the trough's six balls, and the shooter lane's
  auto plunger (2).
- **The Mandalorian** (Premium/LE 1.45.0, `mando_145h`, 2026-11-26; no table here yet): one program
  for the Premium and the LE (folder `mando_le`, boot screen MANDO PRE/LE; the Pro's code is
  `mando_145`, below), numbered as
  Deadpool: coins 86-89, START 83, tournament 84, the Lockdown Button 80 (it fires the Auto Plunger,
  2), tilt 91, slam 94, the CPU board's 101-124. Six balls; boards 1, 8 and 9 (node firmware 1.33),
  the QR scanner (4) and the topper (12, fitted) optional. The LE's mini playfield has two flippers on the
  buttons' second leaves (13 and 14, coils 8 and 9, no EOS switches; `FLIP_UL | FLIP_UR`), six
  targets (70-75), an enter opto (66), a diverter (21) and a motor that moves it between Mini PF Up
  (68) and Down (69): MINI PF CW and CCW, LED lines numbered 173 and 174 as are the Razor Crest's
  FORWARD and BACKWARD (above). The game's adjustments include DISABLE MINI PLAYFIELD and DISABLE
  RAZOR CREST. The mini playfield is node 9's motor channel 0 (set up `00 40 41`: A Mini PF Up, B
  Down): at power-on the game runs it to Up (`53 00 80 00 1027`, power 128, 10 s at most), then to
  Down (`54 00 30 00 1027`, power 48), and the library moves it (mech 0 its place, 0 Up to 1000 Down;
  harness 2026-12-09). The Razor Crest did not run in the harness (attract, Guided Setup, a game
  start, the ball through 66, which starts PROTECT THE CHILD). A fresh NVRAM opens Guided Setup about
  12 s in (door open, Minus, Select: `--press 15:-124:12000 --press 18:111:200 --press 21:109:200`);
  coins on 86 work the coin meter (coil 33, solenoid 51), START turns GAME ON (33) and the trough on,
  BALL 1 and the weapon pick on the LCD, 58 fps. The game also sets `/dev/fb2` to 1280x800 for the
  topper's screen and draws there only when that board answers: display 1 (see the toppers, above;
  lamps to 295). The Pro is `mando_145` (1.45.0, 2026-11-26; Stern's `mando_pro` card: its own program and
  conagent, the other 42 ROMs, root files and kernel the LE's). The LE's cabinet numbers and boards; its
  mini playfield (diverter 21, enter opto 66) has one flipper, the Upper Right Flipper (14, coil 9;
  `FLIP_L | FLIP_UR`), Encounter Targets 1-6 (70-75) and an Encounter Back Entrance (62); no mini
  playfield left flipper (13, coil 8), no motors (no Mini PF Up/Down 68-69, no LED lines 173-174, so
  no shared lamp numbers), no Right Scoop (coil 13, opto 55), Magnet (16) or Right Up Post (19). The
  LE's left scoop is its Left Eject (37, coil 14) and the LE's right scoop lights the U-turn's (93-98,
  flash 170). 17 coils, 99 switches, 226 LED channels, lamps to 171, the same topper's to 295. spike2.vbs' `mando` case gives
  the Pro no upper left key (`swULFlip = 0` when the set has no h, as for Foo Fighters' Pro).
  lptest: boots MANDO PRO V1.45.0; Guided Setup with the LE's recipe; four coins on 86 work the coin
  meter (51), START 83 turns GAME ON (33) and the trough (1) on; flippers 9 -> 3, 10 -> 4, 14 -> 9 (13
  fires nothing), pops 38 -> 11, 39 -> 12 and slings 7 -> 5, 8 -> 6 on the boards, the Lockdown Button
  (80) the Auto Plunger (2); 46-48 fps while I: was busy. On both models the pops fire at once.
  Venom (`venom_107h`, 2026-11-26) has no table yet. One program for the Premium and the LE (VENOM
  PRE/LE; the card also carries Stern's Pro readme: the Pro has its own program, without the moving
  180 scoop, the up/down ramp, the up post and Quick Doppelganger Multiball). What a table needs
  (harness): the cabinet as Foo Fighters' (coins 106-109, START 103, the Lockdown Button 100); the
  180 SCOOP MOTOR (22) is a motor the game runs as a coil until the target position's switch opens
  (its board rule's stop input reads 1 on the wire): SCOOP MOTOR 1, 2 and 3 (84, 85, 87) stay closed
  except while the scoop stands at that position. At power-on the game homes it to position 1 and
  stops at most 20 s later (lptest with all three closed and 84 opening 1.5 s in: the motor stops
  at once). Carnage (15) pulses 32 ms, then holds at 25% for up to 5 s, at power-on and at a game's
  start; CARNAGE BALL HOME (72) and the 50% and 75% optos (73, 74, active high), CARNAGE AWAY (75).
  The 3-bank's DOWN 3 BANK-LEFT/CENTER/RIGHT (47-49) are active high. The game's adjustments
  DISABLE 180 SCOOP MOTOR and DISABLE CARNAGE turn those toys off, as Metallica Remastered's do
  for its toys. The library turns the scoop (mech 0, degrees: SCOOP MOTOR 1 at 0, 2 at 120, 3 at 240
  - the order round is not known, the game never needing it - each switch open within 4 degrees of its
  place, closed elsewhere; 1 s for a third of a turn, the game allowing 20.8 s), so a table closes none
  of 84, 85, 87: the game fires the coil, arms the stop on the place's switch opening 100 ms later and
  counts the opening alone as the arrival.
  Venom Pro 1.07.0 (`venom_107`, 2026-11-27): its own program and conagent (VENOM PRO, folder
  venom_pro), the other 42 ROMs and the kernel the LE's. Its device tables are the LE's less the
  180 scoop (coil 22, SCOOP MOTOR 84, 85, 87, 180 SCOOP MADE 65), the right up ramp (23, R RAMP
  MADE OPTO 66), the up post (24), the loop diverter (21, LOOP HOLE ENTRANCE OPTO 80) and the
  Doppelganger toy (coil 9, DOWN 3 BANK 47-49, lamps 192-198), plus a DOPPELGANGER FLASH (257); the
  same cabinet numbers (spike2.vbs's venom case serves both), boards, Carnage and second display.
  lptest: Guided Setup, 4 coins on 106, START 103 -> GAME ON (33), Carnage, one trough fire,
  CHOOSE A HOST / BALL 1.
- **What a table needs**: the controller from `LoadVPMALT "", "spike2.vbs"` with `vpmInit`, `.Run`
  and `.SolMask(2) = 2` after it (lamps as levels); a timer named **PinMAMETimer** (or a timer of
  the table's that calls PinMAMETimer_Timer at PinMAMEInterval), which core.vbs runs: without it
  PinMAME's clock never passes its first fence and the machine stops 10 ms in, the CPU thread
  spinning, no picture; and a timer named **PulseTimer** (a copy of PinMAMETimer will do), which
  vpmTimer runs from: without it every `vpmTimer.PulseSw` is queued and never sent - targets,
  slingshots, pops, spinners never reach the game (spike2.vbs says so when a table has none);
  `IsArray` around `ChangedLamps` (PinMAME gives Empty when nothing changed); the GI strings from
  `ChangedLamps` (they are lamps); the flippers' EOS switches from their angles; mechs (`GetMech`)
  for the motors and steppers; the ball switches set again once the machine runs; a ScoreView
  `.scv` (LF line endings - with CRLF no window opens) or a display flasher's `LINK` to
  `ctrl://PinMAME/display?id=0`. controller.vbs's `DOF` and `SoundFXDOF` send to Controller -
  PinMAME's, with no `B2SSetData`: a sub that calls them stops there.
- **Stranger Things, King Kong, Foo Fighters, Batman 66, Deadpool**: Stranger Things' Pro is
  `stp_113` (1.13.0, 2026-11-27; Stern's `stranger_things` card: its own program and conagent, the Pro
  build of the program; the node firmware 1.33, root files and kernel are the LE 1.13.0's). The LE's
  cabinet numbers and boards, the screen ramp and its motor and lamps to 174, but the screen rests Down
  in attract (the LE's rests Up): at boot the game runs 2A until Down, at START 1A until Up, then the
  trough. Without the projector (one display: the game never opens `/dev/fb2`), the Telekinesis Lock
  and its Backpanel Lock switches (16; 67, 68), the Left Ramp Diverter (17) and the Demogorgon's kicker
  (25); the Demogorgon Opto (72) stays. spike2.vbs's `stle` case takes it as `stp` too. No Pro table
  yet.
  King Kong: the figure follows coils 24-26's levels; the Kick Target punches back (coil 19) only at
  a ball noted at 73 within 150 ms and 60 units of the hit, so a table closes 73 as the ball hits
  (open 40 ms later), not at vpmTimer's next 40 ms tick. 1.00.0 (`kkong_100h`) and 1.01.0
  (`kkong_101h`) have 0.97.0's (`kkong_097h`) switches, coils and LEDs.
  The Pro is `kkong_101` (1.01.0, 2026-11-26; Stern's `king_kong_pro` card: its own program and
  conagent, KING KONG PRO; the node firmware 1.42, root files and kernel are the LE 1.01.0's). The
  LE's cabinet numbers, both upper flippers (13, 14; EOS 23, 24; coils 8, 9) and all its LEDs,
  without the Kong figure (servos 24-26: no Kong SPI Board, node 10), the Kong Gong and its latch (17,
  13), the center ramp diverter (16) and the train lock (coil 20, optos 59 and 60); boards 1, 4, 8, 9.
  spike2.vbs's `kkong` case fits it as is. lptest: the LE's Guided Setup recipe; four coins on 96 =
  a credit, START 93 = GAME ON (33) and the trough (1); flippers 3, 4, 8, 9 and slings 5, 6 fire in
  play, 33 goes off at each drain and nothing fires after the game; 56.5 fps. No Pro table yet.
  1.03.0 is `kkong_103h` (2026-12-18): its device lists are 1.01.0's line for line (104 switches, 28
  coils, 725 LED channels; boards 1, 4, 8, 9, 10), so a table for 1.01 takes it by name alone. Its own
  program and conagent, system 4.43.0 on OS 2.7.0, node firmware and protocol 1.44 (Godzilla 1.17's
  sizes); root files and kernel are 1.01.0's. lptest: Guided Setup saved with Service Minus, Select
  (`--press 33:1011:200 --press 36:1009:200`); a fresh NVRAM sets the Kong servos (24-26) to 174, 145, 168
  at 13 s. Four coins on 96 = a credit, START 93 = GAME ON (33) and the trough (1); three balls: flippers
  3, 4, 8, 9 and slings 5, 6 fire in play, 33 goes off at each drain, the Gong and its latch (17, 13)
  reset at the end, and nothing fires after the game; 57.5 fps.
  The Pro 1.03.0 is `kkong_103` (2026-12-22), a clone of `kkong_101`: its device lists are 1.01.0's line for
  line (102 switches, 21 coils, 725 LED channels; boards 1, 4, 8, 9: no Kong figure, so nothing answers as
  node 10); its own program and conagent; node firmware 1.44, root files and kernel are the LE 1.03.0's.
  lptest (the LE's recipe): Guided Setup, a credit, START, three balls to the end, no tech alert.
  Foo Fighters: 1.05.0's switches, coils and LEDs are 1.04.0's, model for model (the Pro `ff_105`
  and `ff_104`, the LE `ff_105h` and `ff_104h`), and 1.06.0's are 1.05.0's line for line (`ff_106h` and
  `ff_106`, 2026-12-22: the LE 105 switches and 721 LED channels, the Pro 96 and 409; boards 1, 4, 8, 9),
  with their own program and conagent and node firmware and protocol 1.44 (Godzilla 1.17's); root files
  and kernel are 1.05.0's, and the Pro's other 42 ROMs are the LE's. lptest, both: Guided Setup saved
  (coin door open, Service Minus, Select), four coins on 106 (the coin meter, 51), START 103 = GAME ON
  (33), FORK DOWN (13) and the trough (1), Ball 1 with the song pick; 57 fps. The Lockdown Button is 100;
  the upper right flipper's EOS 24; the GI strings 211, 212, 214 and 215. The LE adds the upper left
  flipper (coil 8, its EOS 23), the outlane up post (10) and the Overlord's magnet (17) and hit coil (19).
  Batman 66 (`bm66_114h`, 1.14.0: one program for every model; it calls itself BATMAN PRE) numbers
  its switches, drivers and lamps as the manual does, and the game's own device tables agree. The
  crane and the turntable are mechs 0 and 1 (their places, Home 0 to Away 1000); the Batmobile
  spinner's encoder is 73/74; the flippers' EOS 11 and 12; the Action Button 79; the GI strings
  135-140; the magnet (20) a level (`SolModCallback`). The TV on the turntable is PinMAME's display
  1: Villain Vision, below.
  Deadpool's Pro (`dpool_116`): standup DEAD and POOL targets (drop banks on the Premium/LE), no
  up/down ramp, one control gate. The Hell House kicker holds its ball for coil 18; the Katana lock
  stacks Lock 1-4 (61-64) on the post (23, held = down); the Lil' Deadpool bank's switches (48-50)
  are closed while a target is down, and the game resets the bank some 0.7 s after it trips it, to
  free a trapped ball (54; harness); the Left Control Gate is 24 (the gate by the truck is fixed on
  the Pro, electric on the Premium/LE); Shooter Lane 2 is 28.
- **James Bond 007** (2022, set `jb007_106h`, Premium/LE 1.06.0, 2026-11-26) is not the 60th
  Anniversary (`jb60_111h`): its playfield, cabinet numbers and boards are its own. One program for the
  Premium and the LE (folder `james_bond_le`; it names JAMES BOND PRO, PREMIUM and LE and has the alerts
  PRO CODE PRESENT ON PRE/LE GAME and PRE/LE CODE PRESENT ON PRO GAME; the Pro's code, `james_bond_pro`,
  is `jb007_106`, below); with a blank cabinet record it boots as JAMES BOND LE. Kernel2021, node firmware
  1.33, the root files the other sets'. The cabinet is numbered as Foo Fighters' (coins 106-109, start
  103, tournament 104, the Action Button 100 - it fires the Auto Plunger, 2, with a ball in the Shooter
  Lane, 22 - tilt 111, slam 114, interlock 1024); an upper left flipper (13, EOS 23, coil 8); one coil
  (23) for both pops. Boards 1, 4, 8, 9, and the backbox speaker lights (node 7, 520-588, optional
  but fitted); the topper (node 12, 200-514) is optional. The jetpack (the program's JetPackMotor, an
  encoder motor; Premium/LE only) is node 9's motor channel 0, mech 0, and the board runs it (the motor
  channel above): home JETPACK HOME OPTO (80) at input 1, JETPACK ENCODER OPTO 1 and 2 (81, 82) at
  inputs 2 and 3, out down 1, out up 2, ramp 0x20, least duty 0x28. At power-on, at a game's start and
  before a calibration the game homes it twice: set up with the outputs swapped and the home input
  turned (`51 00 41 00 00 43 42 00 c0 42 41 ...`), out of the home zone, then as it is
  (`51 00 c1 00 .. 43 42 00 c0 41 42 ...`; the fourth byte varies, without 0x40: no watch input),
  back into it - its zero. Then it polls the status every 16 ms and sends a go when its target changes (counts -2 to 40; 6-40
  is "in range"); at a game's start it goes to 10. In attract it stays home. Service menu, Device
  Tests: Jetpack Motor Calib. (Select twice) homes it (and when the home opto still reads closed,
  runs it out and homes again), then goes to -2, 40 and 1 and checks the count (min -2, max 40, range 42 within 38-42, back at 1): COMPLETE: PASSED, and no
  technician alert; Jetpack Motor Test's - / + / Select send it between 6 and 10. Before
  2026-12-04 a channel had no counter here and the calibration ended with SHUTDOWN - CHECK HOME
  SWITCH. The speed (50 counts a second at full duty) and the lack of stops are
  guesses (-2 to 40 takes 3.8 s). Guided Setup opens ~15 s in, cursor on Language: Minus (wraps to Save &
  Exit), Select (`--press 30:-1024:12000 --press 33:1011:200 --press 36:1009:200`). Harness: 4 coins on
  106 credit a game (the coin meter, solenoid 51, pulses), START turns GAME ON (33) on, BALL 1, the
  trough (1) serves; flippers, slings and pops fire on the boards; 58.9 fps. No VPX table of this
  title yet; one can take the
  jetpack's place from mech 0, the count from the home zone's edge.
  The Pro is `jb007_106` (1.06.0, 2026-11-26; Stern's `james_bond_pro` card: its own program and
  conagent; it calls itself JAMES BOND PRO and has the alert PRE/LE CODE PRESENT ON PRO GAME). The LE's
  cabinet numbers, boards and upper left flipper, without the jetpack (no motor channel or mech, no
  magnet 16, no switches 80-82), the rocket's VUK and lock (coils 17, 21; 57-60), the back ramp up post
  (12), the center lane diverter (15; its EOS, 61, still listed) and the tank hood target (73, lamp 99);
  its pops have a coil each (Left 23, Right 24) and DB5 Roof Open Virtual is 28. Lamps to 186. lptest:
  the LE's Guided Setup recipe; four coins on 106 = a credit, START 103 = GAME ON (33) and the trough
  (1); flippers 3, 4, 8, slings 5, 6, pops 23, 24 fire on the boards; 58-59 fps. No Pro table yet.
  The Uncanny X-Men (`uxm_098h`, 0.98.0: one program for the Premium and the LE, it calls itself
  Uncanny X-Men PRE/LE; the Pro has its own) numbers its switches, drivers and lamps as the manual
  does, which the game's own device tables confirm (343 devices: 109 switches, 21 coils, 212 LED
  channels; boards 1, 4, 8, 9; six balls). The flippers' EOS are 11 and 12, the Danger Room mini
  flipper's 23 (coil 8; its button, 13, is the left flipper key's second leaf in spike2.vbs); the
  Action Button is 90; the GI strings 151-157; the Magneto magnet (14) and the Sentinel finger (15)
  run at levels (the finger holds at a low one and flicks at a high one). The Sentinel head's motor
  (13) is a plain driver turning a cam one way round, the head rising to Sentinel Head Up (71) and
  falling to Down (72); the library turns the cam (motor toys, above: mech 0 is its degrees, Head
  Down 0, Up 180, 0.5 s a move - the game fails a move its switch does not end within 625 ms, timer 0xa
  set at 0x33444), so a table closes neither. What
  the game wants (harness, 2026-11-26): Guided Setup at boot on a blank NVRAM (the 1001+ recipe:
  door open, Minus, Select); coins on 96, START 93 -> GAME ON (33) at once and the trough (1, at
  level 225); it neither homes the head at power-up nor at a game's start, with 72 closed or with
  both open, and ran no ball search in 160 s of a ball in play; its Sentinel Head device test (HEAD
  AWAY/HIT, JAW, MOUTH) runs only with 48V on, i.e. the door shut, while the service buttons work
  only with it open: the motor's direction to the switches and the cam's timing are for a VPX test.
  lptest `--cam` turns such a cam (with `SPIKE2_TOYS=0`).
  The Pro is `uxm_098` (0.98.0, 2026-11-27; Stern's `uncanny_xmen_pro` card: its own program and
  conagent, Uncanny X-Men PRO; the node firmware 1.33, root files and kernel are the LE 0.98.0's). The
  LE's cabinet numbers, Danger Room flipper (13; EOS 23; coil 8), Sentinel jaw (11), mouth (12) and
  targets (67, 69, 70), magnet (14), Cerebro (16), diverter (17), return up post (9) and lamps to 292,
  without the Sentinel head's motor (13; Head Up 71, Down 72), its finger (15) and hand (21), the Sentinel
  Hand Reflex input, and Beast's Lab's captive ball switches (75-77) and their LEDs (133-135); nothing
  added or renumbered; boards 1, 4, 8, 9. spike2.vbs's `uxm` case fits it as is (the Pro keeps the Danger
  Room flipper's button 13). lptest: Guided Setup as the LE's (door open, Minus, Select); four coins on
  96 = a credit, START 93 = GAME ON (33) and the trough (1); flippers 3, 4, the sling 6 and pops 5, 10
  fire from their switches; with a ball in play and no switch for ~20 s the Pro runs a ball search
  (6, 10, 2, 5, then the jaw 11 at level 192 held at 56, the diverter 17 at 180 then 64, Cerebro 16 at
  128, the mouth 12, the up post 9 at 127), which the LE did not in 160 s; 56-59 fps. No Pro table yet.
- **Villain Vision** (Batman 66, 2026-11-16): a small screen on its own node board, an lcdnode (node
  24), that shows stills it holds itself, by number; the game never sends it a picture. The game's
  commands go inside 0xf2, the first byte the screen's own command, 0x98 (harness, 1.14.0; the
  program's own senders, 2026-11-16): `98 [verb]` goes before every still and run, 1 (the run
  loops) or 2 (it plays once and holds its last); `98 [flags][still, u32]` shows a still,
  `98 [flags][first, u32][last, u32][code, u16]` shows first..last, a still each code/1280 s (the
  program's table at 0x711840, {43, 53, 64, 80, 84, 106, 128, 160}: 30 to 8 a second; 820-830
  and the "IN COLOR" card 919-928 at a game's start: 106, 83 ms a still), `80 [level] ...` sets
  the brightness (255 shown, 0 blank: the fades between stills), and `90 [sub]`, the status poll
  (~55 a second), takes 12 bytes whose first four are the still shown. The game's "play first..last
  and wait" (0x4988e4) waits until that still leaves [first, last): the Bat Phone show (0x1e4-0x1f0
  at 80, 62.5 ms) plays its 12 stills, 750 ms, before the hurry-up's next still (scripted lptest
  game, 4 runs: +782-784 ms; +33 when the poll answered zeros). The hurry-up's turntable move
  comes 2.3-2.5 s after the show starts either way (4 runs each), so it does not wait on the show
  there. Verbs 3 and 4
  hold where it is, 5 carries on; 1.14 sends none of them, nor a 1 (its 19 calls all play once).
  Stills come twice, 250 ms apart (the same run again does not start it over). Speed, verbs and
  poll: found by PAD (Pinball Asset Decryptor, https://github.com/davidvanderburgh/pinball-asset-decryptor,
  MIT, Copyright (c) 2026 David Vanderburgh), tools/spike2_emu padlcd.h:191-203, hwshim.c:12716-12800
  and 15437-15452 at e161080e; confirmed in our harness and our own analysis of the 1.14 program.
  Until 2026-11-16 ours took the code as ms (28% slow), `98 02` as stop, and answered the poll with
  zeros. Attract shows 2 (the Game Over card),
  54 (the logo), 720, 591, 601, 1605, 1736, 2066 for ~5.2 s each, fading between them; a game holds
  54. `spike2_tv.h` plays the stills, `spike2_devices::tv_command` keeps them and the brightness (`80
  [level][time]`: a fade over time x 16 ms, the game's 0f = 240 ms, from the board's own program,
  2026-12-13); harness `--tv` prints the still as it changes; the driver (`SPIKE2_INIT_TV`, machine
  driver `spike2_tv`) makes it PinMAME's display 1, 320x240, below the LCD. The stills are not on
  the card (they live in the board's flash), so the picture comes from a folder beside the set,
  `bm66_114h_tv`, one binary PPM (P6, maxval 255, any size: scaled) per still, `<number>.ppm`; a
  still the folder lacks shows black and the log names it once. `spike2_tv_stills.h` reads them
  ahead on a thread of their own (a run's next 16; 64 kept, 15 MB): the board's full set is 3,325
  stills, 0-3324, 766 MB, and a hard disk can take over 300 ms for one. The pictures are the
  board's own, read from its flash chips: Stern's art, so they are in no package and not in this
  repository. They go straight in the folder, unpacked; no other set of pictures is used.
  lptest: display 1 follows attract and a game's start still for still.
  **The cabinet's identity record** (EEPROM 0x50 bytes 0-51; the program's reader 0x2b4f58, our
  analysis 2026-11-16): a seed word and twelve words, each a byte times the next number of an LCG on
  the seed (state * 0x19660d + 1, its top 24 bits); the bytes are a serial (u32), the model code
  (4 bytes), the mains frequency (Hz) and the complement of the sum of the first ten. The model
  code's class (0x2b53c0): Pro "05"/"08", LE "I0"/"06"/"0A", Premium "I2" (the program's own; "999"
  means it)/"I9"/"09", SLE "I3"/"I4"/"0B"; a blank record names none. The service menu then calls the
  machine BATMAN PRE/LE with ID 000000-I2-<MAC>; the LE's record, which the library writes into a
  blank one (`model` in the title's entry, `spike2_pinmame_set_model`, spike2boot `--model`): BATMAN
  LE, 000001-I0-<MAC> (harness, both screens). The record's form: found by PAD (Pinball Asset
  Decryptor, MIT, Copyright (c) 2026 David Vanderburgh), tools/spike2_emu/hwshim.c:4277-4345 and
  plugins/stern/cabinet_model.py:18-21 at e161080e; confirmed in our own analysis of the program.
  **The SLE** (2026-12-28, vpmu issue 32): `bm66_114s`, Batman 66 Super Limited Edition 1.14.0, a clone of
  `bm66_114h` with its ROM list (`#define rom_bm66_114s rom_bm66_114h`). Stern's SLE card is the LE's card byte
  for byte, and the SLE manual's boards, switches, coils and lamps are the LE's, so the set plays from
  `bm66_114h`'s files (`spike2_find_set`: a clone whose ROM list is its parent's takes the parent's folder or zip
  when it has none of its own; Villain Vision's stills then come from `bm66_114h_tv`) and has its own NVRAM. Its
  blank cabinet record gets I3: the program calls itself BATMAN SLE. Nothing in its play asks for the model;
  what an SLE has besides is a unit, an **edition record** (EEPROM 0x50 at 0x1e4, 16 bytes: type, year and
  unique id as u32, the edition number as u16, the complement of the sum of the first 14 bytes; reader
  0x2b52ac, writer 0x2b5a7c). A real SLE's personality file (`/mnt/microsd/personality/bm66` or its
  copy; keys `sle_type`, `sle_year`, `sle_unique_id` and a hash, `sle_data`) names the unit and the
  program keeps it there; with no such file it reads the record (0xa7eec). The unit picks the SLE's
  **first-name callout** (0x1c7994: type 30 for 1986-2016, 50 for 1966-2016, each year a unit, many
  without a name), and the adjustment **SLE Custom Speech** (AD 326, in Adjustments > Game Play
  Settings > Game Settings > Misc Game: Disabled, Default - the unit's own, the default -, then Alex ...
  Victor, 58 names, sounds 0x62c-0x665) picks another; with no unit (type and year -1) the program says
  no name at all. It is said once in a timed mode (task 0x98, 0x2ec20, started from four features by
  0x2f1e4), some 19 s in, through the program's sound call 0x3550c8. So the library fills a blank
  edition record on an SLE (`provision_edition_record`, models I3, I4, 0B): type 50, year 1966, unit 31
  (one with no name of its own), number 0 (no "#nnn" after BATMAN SLE); the player picks the name in
  the service menu. The VPMU app counts the set Ready where `bm66_114h`'s files are (a clone whose ROMs
  are its parent's, every name and checksum), and Add a game says the card gives both.
  **The LE/SLE Topper** (node 13, the program's "LE/SLE Topper (Optional)"), which both models have, is
  fitted on both since 2026-12-28 (lamps to 218: Bat Signal 176, Logo 177, beacons 178/179, Mars Lights
  180-191, Robin GI 192-197, Batman GI 199-204, speaker lights 208-212, 215-218); the Accessory Topper (node
  12) is not. With the topper fitted, an LE's NVRAM saved after the same timetable differs in 14 bytes
  (counter-like, not traced). A settings file saved before (by 1.4.5, and the cabinet's played one) keeps
  every setting and score, with no update screen and no technician alert.
- **Modified cards** (2026-12-16): `uxm_098hc` (LE, a clone of `uxm_098h`) and `uxm_098c` (Pro, of `uxm_098`),
  Silentcorp's Animated Series MOD of The Uncanny X-Men 0.98.0, added with permission; named as upstream names
  Stern's Colored MODs (`xmn_151hc`, `xmn_151c`), "unofficial ... MOD" in the long name, maker "Stern / Silentcorp"
  (until 2026-12-24 the LE was `uxm_098ch`: a set built under that name plays once renamed, its `.nv` too). Next to Stern's
  sets only `game`, `image.bin`,
  `assets/lcd/GameLogo.png`, some `scene.radium` files and the videos (`scene.assets/*/*.asset`) differ; the
  other 43 ROMs are the same files. The program has some other texts, its check of its files passed over, and
  one more segment, code and data in one, where its GNU_STACK header was: `load_elf` keeps the program's own
  code and data ranges (the first of each), where the devices' tables are. Devices and switches are the stock
  sets'; spike2.vbs's `uxm` case fits both.
- **Older versions** (2026-11-27), each a clone of the newer set, which stays the parent; each card picks only its
  own builder row (the versions differ in their files' sizes, checked both ways). `stle_112h` (Stranger Things LE
  1.12.0, of `stle_113h`) and `bm66_113h` (Batman 66 1.13.0, of `bm66_114h`; BATMAN PRE, one program for every
  model, as 1.14) have the newer version's switches, LEDs, boards, root files and kernel (Batman: its motor
  channels too), node firmware 1.19 (15 files, so 42 ROMs; the newer 1.33) and none of its online-service
  files. Their programs (the older SDK) have no table of the manual's coil numbers, and their device tables'
  own are not the parent's: Stranger Things 1.12's flippers are 5/6 and slings 3/4 (1.13: 3/4, 5/6), its
  meters 0; Batman 1.13's are all 0, and PinMAME keys coils by number, so 51-69 all read the shaker motor and
  no GAME ON came. So **a clone whose program has no such table takes its parent's numbers by name**
  (`spike2_coilNumbers` in `spike2.c`, the parent's own device table as `scripts/spike2/coil_numbers.py` reads
  it through spike2boot `--list`, so the parent's set need not be there; the library's
  `config::coil_numbers`): all 20 and 19 coils are named as in the parent (in capitals) and sit on the same
  outputs, so the parent's table runs the older version unchanged. A coil the parent lacks would keep its own
  number if not 0 and no other coil's, else 0 (logged). A program with the table keeps its own, as every
  other set in the tree (spike2boot `--list` on all of them); two leave coils at 0 even so: Aerosmith 1.15's
  Ticket Dispenser (LE and Pro; 1.16: 35), alone at 0, so on 53 as 1.16's, and Iron Maiden 1.17's six motor
  outputs (lock and diverter, node 9 outputs 56-61, which 1.18 lists as no coils), which share solenoids 54-59
  and all read the first. Stranger Things 1.12 asks for the mode of play after START (START again). Batman's
  Villain Vision stills come from `bm66_113h_tv`. `beatles_128h` (The Beatles 1.28.0, of `beatles_129h`) is
  1.29 but for the program (1.29 fixes Medley Mania's super jackpot), conagent, image.bin, the release notes and
  the node firmware's bytes (1.33 in both, the same sizes); its device tables are 1.29's to the name.
  `beatles_129h` is the Gold, the Platinum and the Diamond: Stern's 1.29 Diamond card is the regular 1.29 card
  byte for byte (both zips 1,710,715,217 B, the same image inside, CRC c1628147; the builder makes a7fdcfc1 of
  either), the program names no edition (only PRE/LE and PRO), and the manual, one for the three, gives them one
  set of switches, coils and lamps: they differ in the cabinet (translite or mirror backglass, decals, trim,
  hinges, legs). So there is no `beatles_129d`. Harness
  (lptest, online service off): Guided Setup opens at boot (Minus, Select: 1011/1009 on Stranger Things, 111/109 on
  the others); Stranger Things 1.12, Batman 1.13 and The Beatles 1.28 then go coins, START, GAME ON (33), the
  trough (1), flippers and slings, as their parents (The Beatles 1.29 the same, script for script): the coin
  meter on 51, flippers 3/4 and slings 5/6 on the first two, Batman's shaker only on its own 7.
- **Metallica Remastered** (2024, `mtlr_104h`) was made as Premium and LE only, one program for
  both (it calls itself METALLICA REMASTERED LE and stops on a Pro: "PRE/LE CODE PRESENT ON PRO
  GAME"), on the 2013 game's playfield with four toys more: the Hammer, the Snake's jaw lock, the
  Coffin's magnet lock and the sliding Grave Marker. The game itself turns those toys off
  (Adjustments > Machine Settings > Device Enables: Disable Grave Marker Motor, Disable Coffin
  Magnet, Disable Hammer Coil, Disable Snake Jaw - the last sets Snake Lock Holds Ball to No): so
  set, the LE plays on the 2013 playfield with no stand-ins and no alerts in attract, and the Grave
  Marker motor no longer runs its 10 s search at power-on. With it on, the library turns the marker
  (mech 0, degrees: Grave Marker Up, 75, at 0 - the rest place - and Dn, 74, at 180; 1.5 s a move, the
  game allowing 10 s; one 0x41 rule a move until the place's switch closes; its byte 34 names Grave
  Motor Stopped Virtual, 52, the board's input 63, which the library makes while the coil runs - the
  board's own use of it is not settled), so a table closes neither. The coffin magnet's board, node 10
  (magsensornode), gets the magnet's mode on 0x50 - six bytes, idle at power-on and at every game start
  even with the magnet off, grab when the lock lights - not the motor form: read as a motor, idle put out
  the Coffin Flash (192) for good. With it on, the library is that board: the table closes Hammer Magnet
  Detect (83) while a ball is on the magnet, and the library answers with the two status bits (85 looking,
  86 magnet on) and Grab Success (84), the ball still there after the grab time. GetMech(1) is the magnet
  for the table: 0 idle, 1 looking for a ball, 2 on. 84-86 are the board's answers to the game and never
  show in `Controller.Switch`; the log's `switch closures` lines count them (85 = the game armed it, 86 and
  84 = it caught a ball). The game arms it about a second after the lock lights, not in a multiball. The game
  then holds the ball about 1.5 s, lowers the
  coffin (24, with the Hammer, 14), wants Coffin Magnet Down (68), puts the magnet out, and counts the
  lock at Coffin Lock 1-3 (69-71); the third lock starts Coffin Multiball and opens Coffin Lock (15).
  A playfield with no place for the ball keeps Disable Coffin Magnet at Yes. Six balls in the trough; the magnets on
  coils 8 and 27; the inline drop targets closed while down (with 39-41 closed the game fires 3 Bank
  Drop at a game's start); the Action Button 90; the loop spinners 34 and 60; the GI strings
  181-183 and 185-187 (white, red, blue). 1.05.0 (`mtlr_105h`) has 1.04.0's switches, coils, LEDs
  and boards (its own program and conagent, node firmware 1.42) and takes 1.04.0's NVRAM as it is:
  Guided Setup done, the four toys still off.
- **A title with no table yet**: JAWS (2024, set `jaws_102h`, LE 1.02.0). One program for the Premium, the LE
  and the Anniversary Premium (it calls itself JAWS PRE/LE, names JAWS ANNIVERSARY PREMIUM EDITION, and checks
  "PRE/LE CODE PRESENT ON PRO GAME"); the Pro has its own program and, by its manual, lacks the upper playfield and its
  flipper (9, EOS 24; 80-82), the shark's motor (13; Shark Up-Mag 68, Down-Mag 69, Shark Hit 70) and the
  3-bank's drop coil (17; its 36-38 are standups there). What a table has to do, from the harness
  (lptest, 2026-11-26): the Up Right Flipper Button (14) fires the Mid Right flipper (8) and the upper
  playfield's (9) together; the Action Button (90) fires the Auto Plunger (2); the library moves the shark fin
  (above) and closes Shark Position 1-7 (55-61) as it passes them, so a table shows it from mech 0 (0 at
  Position 1, 1000 at 7) and closes none of them; the shark rises and falls while Shark Motor Up/Down (13) is
  on - one way round, Up-Mag (68) and Down-Mag (69) half a turn apart - and the library turns it too (mech 1,
  degrees: Up 0, Down 180; 1.5 s a move, the game allowing 10 s): at power-on with neither made the game runs
  it to Up (one 0x41 rule, power 90 = SHARK MOTOR SPEED, stop input Up-Mag), at a game's start to Down; the 3-bank's optos
  36-38 are CLOSED while a target is down, and 3 Bank Drop (17) resets the bank 50 ms after the third goes
  down. The inlane up posts (15, 16; virtual switches 107, 108) and the Shark Fin target's coil (14, virtual
  109; the program's FIN TARGET draw and hold) are the game's rules in play: in the harness they fired in the
  ball search only. The Fishing Reel (49) and the upper playfield's Ship Wheel (81) are spinners read by
  magnetic sensors. Six balls in the trough (15-20, Trough 1 = 20).
  The Pro 1.02.0 (`jaws_102`, folder `jaws_pro`; 2026-11-27): its own program (it calls itself JAWS PRO and has
  the check "PRO SOFTWARE ON PREMIUM / LE HARDWARE") and conagent, the other 42 ROMs the LE's. The
  LE's cabinet numbers, fin motor (mech 0, the same set-up), Mid Right flipper, fin target coil (14), inlane up posts
  and pop; no upper playfield (coil 9, switches 24, 80-82, lamps 170-176, 203, 204), no shark motor (13; 68-70), no
  3-bank drop coil (17: its 3-bank is standups, 36-38), no Orca backboard lights (156, 157), Mid Right Spotlight
  (189) or Backpanel Ramp Flash (199); lamps to 201. The Up Right Flipper Button (14) fires the Mid Right flipper
  (8) alone, so `spike2.vbs`'s `jaws` case serves both. lptest, warm, 57 fps: Guided Setup, coins on 96, START (93)
  -> GAME ON (33), Trough (1), BALL 1 / SKILL SHOT; the fin homes 1 -> 7 -> 4 as the LE's.
- **A set without a table yet**: Led Zeppelin (2020, set `lz_122h`, 1.22.0, 2026-11-26; no VPX table of
  it here, from any author). One program for the Premium and the LE (folder `led_zeppelin_le`; the boot
  screen says LED ZEPPELIN PRE/LE, the program stops on a Pro: "PRE/LE CODE PRESENT ON PRO GAME"; the
  Pro's code is `lz_122`, below). Its own cabinet numbers: coins 91 (left), 92 (right), 93 (center), 94 (fourth, a
  dollar: four meter pulses), START 88, tournament 89, the Lockdown Button 85, tilt 96, slam 99; the
  CPU board's 101-124, interlock 124; an upper right flipper (14, EOS 24, coil 9). Six balls, boards
  1, 8 and 9, and the cabinet lights (2, 200-487) and backbox speaker lights (7, 500-568), optional
  but fitted; the QR scanner (4) and the topper (12: lights 180-195 and its two motors, Left and
  Right Servo, coils 29 and 30) are optional; the topper is fitted (`spike2boot --list`). No motor channels or steppers, so no mechs. What the
  game wants of a table (harness and lptest, 2026-11-26): Electric Magic (Premium/LE) is plain drivers
  and switches - its motor (24) runs one way until Electric Magic Motor Up (70) or Down (71) closes,
  half a turn apart, and the library turns it (mech 0, degrees: Down 0, Up 180; 1.5 s a move, the game
  allowing 10 s) and closes them: at power-on with neither made the game runs it to Down (one 0x41
  rule, power 180, stop input DOWN 71; at Down or Up it stays - harness 2026-12-09), at a game's start
  to Down, and after a plunge (22) and the Entrance Opto (68) to Up some 4 s later (lptest `--bank
  24:71:70:1500`, with `SPIKE2_TOYS=0`); its magnet (25), backstop (26) and
  Spinner and Magnet Optos (66, 67) are the table's too (the magnet and backstop did not fire in a
  short probe with Electric Magic unlit). A fresh NVRAM opens Guided Setup ~12 s in: the 101+ recipe
  (`--press 28:-124:14000 --press 31:111:200 --press 34:109:200`); then 4 coins on 91 = 1 credit,
  START (88) -> GAME ON (33), the motor to Down, the trough, BALL 1 and the song pick; 58.6-59.1 fps;
  no validation banner in a game after 200 s of attract. The song starts at the ball's first
  playfield switch, its clip one of `scene.assets/2.asset/0-9.asset` (83-397 MB, 2-6 minutes):
  before 2026-11-27 opening it stopped the machine (see the gstreamer paragraph), and the pops hit
  meanwhile (48 -> 18, 49 -> 19, 50 -> 20, node 9, each its own rule) fired together when it went on.
  The Pro is `lz_122` (1.22.0, 2026-11-26; Stern's `led_zeppelin_pro` card: its own program and conagent,
  the other 42 ROMs, root files and kernel the LE's; it boots as LED ZEPPELIN PRO and has the alert PRE/LE
  CODE PRESENT ON PRO GAME). The LE's cabinet numbers, boards and upper right flipper, without Electric
  Magic (no motor 24, magnet 25 or backstop 26; no switches 66-68, 70, 71; its lamps 75-84 gone, 137-139
  unnumbered) or the backpanel's song lamps (141-150); switch 61 is the Hermit Target (the LE's Side Ramp
  Exit Opto) and lamp 26 UK 1971 (the LE's Electric Magic insert). 20 coils, 91 switches, 480 LED
  channels, lamps to 174. lptest: the LE's Guided Setup recipe; four coins on 91 = a credit, START 88 =
  GAME ON (33) and the trough (1); flippers 3, 4, 9 and slings 5, 6 fire on the boards; 54-59 fps (lower
  while I: was busy). Its pops are the LE's (48 -> 18, 49 -> 19, 50 -> 20, node 9): each fires its own
  coil at once, the song's start no longer stopping the machine (2026-11-27). No Pro table yet.
- **Rush** (2022): the LE 1.19.0 is `rush_119h` (tester PR #2); the Pro is `rush_119` (1.19.0, 2026-11-26;
  Stern's `rush_pro` card: its own program, conagent, image.bin and 74 LCD scenes; it calls itself RUSH PRO
  and has the alert PRE/LE CODE PRESENT ON PRO GAME; the node firmware 1.33, root files and kernel are the
  LE's). The LE's cabinet numbers (coins 76-79, START 73, tilt 81, slam 84, Lockdown Button 70) and upper
  right flipper (14, EOS 24, coil 9), without the stepper board (node 10: no Drum Clock, CLOCK 1-12 lamps
  129-140, no Time Machine lift ramp, its lamps 144-149; so no mechs), the VUK (coil 22; 55 is the Top
  Target), the side scoop's eject and trough lock (20, 18; no Lower Side Scoop, 41), the up post (12; 32 is
  the Instrument Target) and the blue GI strings (153, 156); 56 is the Center Ramp Opto, with a Center Ramp
  Flash (175). With nothing of its own past 100 its CPU board's inputs are 101-124 (interlock 124, DIPs
  101-108, service 109-112), not the LE's 1001-1024: spike2.vbs's `rush` case has the LE's and would need
  `If Right(LCase(aGame), 1) <> "h"` for a Pro table (not done). Boards 1, 4, 8, 9. A fresh NVRAM opens
  Guided Setup at boot with the cursor on Language (`--press 25:111:200 --press 28:109:200`: Minus wraps
  to Save & Exit, Select); then 4 coins on 76 = 1 credit, START 73 -> GAME ON (33) and the trough (1),
  Lockdown 70 -> auto plunger (2), slings 5, 6 and flippers 3, 4, 9 fire on the boards, 33 off at the end
  of each ball; no LE-only coil fires. 45-51 fps with I: shared with another set build. No Pro table yet.
- **Godzilla** (2021): the LE 1.14.0 is `godzilla_114h`, 1.15.0 `godzilla_115h` (node firmware 1.35, otherwise as
  1.14), 1.16.0 `godzilla_116h` (2026-11-27; it calls itself
  GODZILLA PRE/LE: 1.14's switches, coils, LEDs, boards and stepper set-up, node firmware 1.36) and its Pro
  `godzilla_116` (Stern's `godzilla_pro` card: its own program, conagent, image.bin and 6 LCD scenes, GODZILLA PRO;
  the rest is the LE 1.16.0's). The Pro has the LE's cabinet (coins 76-79, START 73, Action Button 70, tilt 81,
  slam 84; the CPU board 101 on, interlock 125) and upper left flipper (13, EOS 23, coil 8), without the stepper
  board (node 10: no building, 55/56, no mech), the shield motor (12; optos 41, 42; Shield Target Center 39), the
  bridge (13), the Mechagodzilla magnet (17) and the VUK (18; optos 63, 64); lamps to 180 (the LE 182);
  spike2.vbs's `godzilla` case fits it as is.
  1.17.0 is `godzilla_117h` and `godzilla_117` (2026-12-15): their device lists are 1.16.0's line for line, so a
  table for 1.16 takes them by name alone. Node firmware and protocol 1.44, the first set with it. Against 1.16's
  frames (the same scripted game on both): `0x41` ends in one more byte, a rule goes off with the short [coil]
  where 1.16 sent zeros, and each board gets `0x16` three times at start ([0-2][0][0], no reply). pinnode 1.44.0's
  own code: the byte names another coil of the board, whose timer (a rule's lockout) it cuts to 25 ticks when this
  coil's end-of-stroke re-pulses, over 8 for none - the game sends ff in every rule seen; of 0x1x it runs 0x10 to
  0x15 only, so `0x16` does nothing. In the bench pinnode 1.33.0 and 1.44.0 drive the game's own rules the same
  tick by tick (flippers, slings and pop on 7 press patterns, the shield motor to its stop switches), so the
  rules here stand. Harness: three balls to GAME OVER on both, 55-57 fps.
  On all of them a fresh NVRAM opens Guided Setup at boot, cursor on Language: with
  no coins or START meanwhile (lptest `--coins 0 --start-at 9999`; its default START at 12 s opens the language
  list if the menu is up) `--press 25:111:200 --press 28:109:200`. Then 4 coins on 76 = 1 credit, START 73 ->
  GAME ON (33) and the trough (1), Action 70 -> the auto plunger (2), slings 5, 6, the pop 9 and flippers 3, 4, 8
  fire on the boards (the LE also its shield motor 12, bridge 13 and VUK 18; the Pro none of those). The first
  run of a set read cold from a busy USB disk crawls (0.4-6 fps); warm, 40-57 fps.
- **Device lists**: `PINMAME_DEVICES=<directory>` in the environment makes the driver write
  `<directory>/<set>.csv`, every switch, coil, servo, motor and lamp of the machine, once it runs
  (`spike2_write_devices()` in `src/wpc/spike2.c`), and again each time the game sets up another of
  the motors its boards run or the library finds which toy one moves (Jurassic Park's T-Rex, about
  10 s in: let the game run half a minute). Any host writes it, so no tool is needed: set the variable
  for the account (Windows: "Edit environment variables for your account"; the folder must exist),
  start VPX and the table, and the list is in the folder; take the variable away again after.
  `spike2_lptest --devices <dir>` sets it for the library (`_putenv_s` for a shared C runtime,
  `SetEnvironmentVariableA` for a static one) and makes the folder. Columns
  `kind,pinmame,number,address,name,details`:
  - `kind`: a coil named SERVO is a `servo`, one named MOTOR a `motor` (the solenoid's level is the
    setpoint or the drive).
  - `pinmame`: the number a table uses - `Controller.Switch(n)`, the solenoid, the lamp, `mech n` for
    `GetMech(n)`. It is the manual's ID, but for the CPU board's switches (the manual's C1-C32: 101 up,
    or 1001 up where the title's own go past 100) and for coils past 32 (solenoids 51 on; `number` has
    the manual's). Rows without one are devices PinMAME does not expose, the details say why: a
    board's own virtual inputs (no manual number), an optional board's LEDs where it is not fitted, a
    channel with Light Reference 0.
  - `address`: the board address as the manual's Switch, Driver and Light Reference tables print it
    beside the ID: the node board, `SW`, `DR` or `LP`, and the position on that board. The Beatles'
    `8-DR-1` is the Trough, coil 1; its `9-DR-6` is coil 15: a table uses the ID, not the address. It
    comes from the game's own device table, as the game prints it in its service menu
    (`"%d%s-%s-%d"`: the board's address, nothing, the type, the position). Compared with the tables
    of 41 manuals, Aerosmith's to King Kong's (2026-12-14), address and ID together: 10,894 of the
    10,938 addresses they print are the same device here (6 of them by another number: three toys'
    drives). 18 are not in the set: devices the newer code no longer has (The Beatles' ticket dispenser)
    or misprints (Deadpool's `9-SW-09`). 26 are another device here: the Deadpool Pro and Dungeons &
    Dragons Pro manuals have the addresses of some parts the other way round (Deadpool's D-E-A-D targets
    and inserts; D&D's White 1 and Blue 2, Blue 3 and Orange 3, White 3 and Purple 3). The list has the
    game's own, and so do both games' LE manuals; the IDs and names are the same in all of them. No
    address: GAME ON, which is not a device, and the rows of `mech n` a board or the library moves.
  - `name`: the game's own from its tables. A motor a board runs has none there: its row names its
    board and its kind, or the toy the library moves (`spike2_devices::motor_description()`).
  - `details`: what a motor's position is - what `GetMech` returns: a channel's drive, a flag's angle,
    an encoder's or a stepper's count, a toy's place (0-1000, or 0-359 degrees; see "Motor toys the
    library moves" below) - and the switches that follow it, for a toy each one's place. The coil or
    LED lines that drive a toy name it and its mech. Where a board runs a motor, the LED channels it
    names as its drive lines (Stepper Ph0, Motor A Enable) come after the motors and the toys as mechs
    too, as `spike2_mech()` has them. The switches' `closed at rest` is as the first list found them.
  With `SPIKE2_TOYS=0` there are no toys: a channel's position is its drive again.
- **`spike2_lptest`** (`src/spike2/spike2_lptest.cpp`, MinGW: `g++ -std=c++20 -O2 -static`; C++20 for
  ControllerPlugin.h) runs a set through `pinmame64.dll` as VPX would: coins, START and switch presses
  on a timetable (from when the machine runs), the LCD saved once a second, coils, lamps and sound
  reported. `SPIKE2_LOG=1` passes the subsystem's log on. `--lamp <n>` (repeatable) prints that lamp's
  level as it changes. `--axis <mech>:<ms>:<half>:<start>:<switch>@<place>,...` (repeatable) is a toy
  a motor channel drives along a track, as a table would move it (for a toy the library moves, only with
  `SPIKE2_TOYS=0`): the mech's sign is the drive (-1
  toward 0, +1 toward 1), it crosses the track in `ms`, and each switch is closed within `half` of its
  place (Batman 66's crane: `--axis "0:1500:0.02:0:59@0,58@0.2,57@0.4,56@0.6,55@0.8,54@1"`). `--cam
  <solenoid>:<ms>:<half>:<start>:<switch>@<place>,...` (repeatable) is a cam a coil turns one way round
  while it is on, once round in `ms`, each switch closed within `half` (of a turn) of its place (The
  Uncanny X-Men's Sentinel head, with `SPIKE2_TOYS=0`: `--cam "13:5300:0.035:0:72@0,71@0.5"`; with the
  library's toys a `--cam` or `--bank` on a coil toy the library moves fights it); a solenoid's level is printed
  when it is not 0 or 1 (the boards' PWM). `--memmap <platform.json> <map.json>`
  hands the library a memory map and prints the "Game States" it makes of it as they change (a
  minimal plugin host, as `spike1_lptest` has it); `--read-memory <address>:<bytes>` prints game
  memory through `PinmameReadMainCPUMemory` as it changes.
- **`vpmu_view`** (lptest `--window`; `src/spike2/spike2_lpview.cpp`) watches a game without VPX: the
  displays live in a window (display 0, a SPIKE 2 LCD or a DMD drawn large, and beside it display 1
  where the title has one: Venom's 800x480 topper, The Mandalorian's 1280x800 one, Stranger Things'
  projector, Star Wars LE's mini LCD, Batman 66's Villain Vision), the sound through the speakers (waveOut), and keys for the cabinet's
  switches. Built from lptest's sources, so every lptest option still works in the window (`--set` for
  a switch closed at rest, `--press`, `--axis`, `--frames`, `--wav`): `g++ -std=c++20 -O2 -static
  [-DSPIKE2_LPTEST_VIEW -o vpmu_view.exe] spike2_lptest.cpp spike2_lpview.cpp -lgdi32 -lwinmm` (the
  define turns the window on without `--window`), or MSVC as the VPMU package builds it (C++20,
  static runtime, `SPIKE2_LPTEST_VIEW`, gdi32, winmm and user32).
  - Run: `vpmu_view <set>`, e.g. `vpmu_view venom_107h`. The library and folders come from the command
    line (`--library <dll>`, `--vpm <PinMAME folder>`, `--roms <folder>[;<folder>...]`, `--nvram
    <folder>`), else from `vpmu_view.ini` beside the exe (`library=`, `vpm=`, `roms=`, `nvram=`, and
    `env=NAME=VALUE` lines set for the library when the environment has none), else where the VPMU
    plugin looks in VPX: VPX's own setting for it (`[Plugin.VPMU] PinMAMEPath` in the newest
    `%APPDATA%\VPinballX\<version>\VPinballX.ini`, else the `pinmame` folder there), then Visual
    PinMAME's (its install folder, its ROM and NVRAM folder settings); the library from `vpmu64.dll`
    (or `pinmame64.dll`) beside the exe when none is named, else VPMU's plugin: `plugins\vpmu` below
    the exe (the unpacked package), the plugin folder VPMU's setup names in `vpmu-setup.ini` beside the
    exe, the newest `%APPDATA%\VPinballX\<version>\plugins\vpmu`. The VPMU package (from 1.2.7) puts
    `vpmu_view.exe` beside `VPMU.exe`, whose Watch starts it with `--library` and the set's folders;
    so it runs any set the VPX tables do.
    Sets are read where they are (`--roms` may list several folders, first found wins); NVRAM goes to
    the PinMAME folder's `nvram` (or `--nvram`), the same one the tables use unless told otherwise. The
    old `vpmu_view <library> <vpm path> <set>` still works. The package's viewer is linked with
    `vpmu_view.manifest` (UTF-8 as its code page, Windows 10 1903 and later), so all these folders may
    have any letters in their names; `vpmu_view.ini` is UTF-8 then.
  - ANGLE draws a SPIKE 2 LCD (the game's own OpenGL ES): `libEGL.dll` and `libGLESv2.dll` beside the
    library (the VPMU package has them in `plugins\vpmu`; VPX itself does not ship ANGLE), or in the
    folder `SPIKE2_ANGLE` names; its shader compiler `d3dcompiler_47.dll` comes with Windows 10 and 11. The viewer prints the folder it found them in, and a warning when they are missing (the LCD
    then stays black; DMD games need none).
  - It runs until the window closes, drops coins and presses START only when `--coins` / `--start-at`
    ask. Keys (VPX's): 5 4 3 6 coin slots 1-4, 1 START, left/right Shift the flippers (with an upper
    flipper, or the button's second switch, A and ' alone), Space or Enter the Action/Lockdown Button,
    T tilt, Home slam, 7 8 9 0 Back Minus Plus Select (Escape Down Up Enter on Williams-numbered games),
    End opens/shuts the coin door (interlock), S then a number then Enter presses any switch for
    `--pulse` ms (200; `-` first opens a closed-at-rest one, H holds/lets go; number-pad digits start it
    too), M mute, F11 full screen, Esc or Q quit: the machine stops and the game commits its NVRAM
    before the window goes (Ctrl+C in the console does the same).
  - The numbers come from each title's VPX script (`cabinet_for`): spike2.vbs's `spike2Cabinet` for
    SPIKE 2 (Select 1009 where the interlock is past 1000, as spike2.c numbers the CPU board, else 109);
    wpc.vbs's for the Chicago Gaming remakes, Cactus Canyon and FunHouse 2.0 (coins 1-4, START 13,
    Escape/Down/Up/Enter 5-8, coin door 22); cgc.vbs's for Pulp Fiction. A title also gets what its
    table always gives its machine (TMNT LE's switches at rest, the coin door shut; Batman 66's crane
    and turntable only with `SPIKE2_TOYS=0`, as the library moves them otherwise). A set it lacks takes `--coin --start --flippers <L>:<R>[:<UL>:<UR>] --launch
    --door --service`. `--background` opens the window without the keyboard (a test beside other work),
    `--mute` without sound.
  - The machine runs a little under its 60 frames (56-59), so its sound comes short of 44.1 kHz: the
    speaker reads it at the speed it comes in (measured, 85-105%) with 80 ms in hand, as the machine
    stops 50-150 ms now and then (START, a clip starting); `LPVIEW_DEBUG=1` prints each gap and stop.
    Shown 2026-12-06 through VPX's installed `plugins\vpmu\vpmu64.dll`: tmnt_159h (START -> GAME ON),
    venom_107h (both screens), swars_131h, jpark_116h, bm66_114h (with Villain Vision), afmr_100.
- **Memory maps** (VPX's `plugins\pinmame\memmaps`, libpinmame's `PinmameSetMemMap`) read a game's
  variables at fixed addresses. A Spike 2 game's are in the guest's memory, not CPU 0's, so the driver
  sets `core_readMemoryHook` (core.h, the same hook Spike 1 uses: branch `spike1-memmap`) while the
  machine runs, and `spike2_pinmame_read_memory()` copies through `spike2_memory::read_shared()`
  from any thread: the pages as the page table shows them, a lazy page not yet touched from its
  file's bytes, under a lock the calls that change mappings take too. The games are fixed-address
  executables (ELF EXEC, loaded at 0x8000: Rush, Stranger Things), so their statics stay put; but they are stripped
  (only `.dynsym`), so a map's addresses must be found per title, not read from symbols as Spike 1's
  `spike1_memmap.py` does. Rush 1.19's `.data` and `.bss` run from 0x5d3000 to 0xb6edd14 and hold
  the coin and switch counters (lptest `--read-memory 0x0b6463c8:4`: 1-4 with four coins, 59 fps).
  `scripts/spike2/spike2_memmap.py <game> <set> -o <set>.map.json [--platform stern-spike2.json]`
  writes a map from the program's own service-menu tables, found by their structure (a 12-byte
  descriptor {data, count, size} in the writable segment, entries pointing at their names):
  adjustments (44-byte entries: value block, default, min, max, step, name at +0x18, help at +0x20),
  audits (the menu's 28-byte entries, index << 16 | kind at +0x10, into a table of 16-byte entries
  whose first word is the count's block) and high scores (36-byte entries: block with initials at
  +0x20 and a u64 at +0x48; GRAND CHAMPION and HIGH SCORE #n, the rest mode champions). Found in all
  the sets here from Deadpool 1.16 on (Guardians 1.15 too); Aerosmith 1.15 has none of these forms.
  Game state: free play, balls per game and the credit limit from the adjustments; credits, players,
  the player up, the ball, game over and the scores are plain variables no table names, measured per
  set into `spike2_memmap_state.json` by `scripts/spike2/spike2_gamestate.py` (`--harness --set
  --folder --game --nvram --work [--key --state] [--extra]`): ten harness runs that differ in one
  thing (attract, 4 and 8 coins, START once and twice, a ball ended by tilt - no ball save - for ball
  2 and for player 2, a ball scored on while in play, a game tilted out, a game whose balls the
  keeper moves), the program's data and bss dumped at their ends and at ~150 points (`--dump-at`,
  `--dump-range`), and the addresses whose values move as each must, relative and never off the LCD
  (credits up with coins and down one a START; a game-over bit set in every attract snapshot and
  clear at every second of a game, the byte holding that bit alone in attract first; four u64
  scores, the largest - a feature's tally can move with it). Switches by name from the harness's
  list; D&D's dragon hold and TMNT's van in `--extra`. Snapshots at a few points in a game are not
  enough: Deadpool's first pick (0x731480) was a byte of display flags that is clear at times in a
  game and set at others (a second-by-second trace: d8 58 08 f8 78...); its game-state byte
  (0x73a6fe) is 0x10 in attract, 0 through the game, 0x98 for a few seconds as it ends, 0x10 again
  - as Spike 1's sys_gs_flags. Credits are byte 4 of the credit block, four u64 scores 8 bytes apart.
  Rush 1.19 was measured by hand first, against the LCD; the tool gives the same addresses (for the
  player count another copy that moves with the first: lptest, both 1 after START).
  Proof through pinmame64.dll (lptest `--memmap`):
  Rush - Game Over 1 to 0 at START, credits, players, the score with pop bumpers, Balls Per Game 3,
  Grand Champion JDB 75,000,000; King Kong 0.97 - Grand Champion FLN 60,000,000, audits. Then each
  measured set (8 coins, START, three hits on a scoring switch): Deadpool, D&D, King Kong, Jurassic
  Park, Star Wars, Iron Maiden, Guardians, Stranger Things, Rush - credits up with the coins and down
  one at START, Game Over 1 to 0 at START and 0 to the run's end (20 s; no ball moves in lptest, so
  the trough fires again and again - the display byte Deadpool's first pick was came and went there),
  Player Count 1, the score up on each hit. TMNT: the harness only (its driver is on its own branch).
  Not measured: Aerosmith (older tables), Bond and The Beatles (the harness's balls get no further
  than ball 1 - Bond fires its trough again with a ball in the shooter lane).
- **A table's script reads the same memory** with `Controller.ReadMemory32(address, otherwise)`,
  `ReadMemory8(address, otherwise)` and `ReadMemory(address, size)` (an array of bytes): the plugin's own
  commands, through libpinmame's `PinmameReadMainCPUValue` / `PinmameReadMainCPUMemory` and the hook
  above. They only read. An address the game does not have, no game, a game still starting: `otherwise`,
  or an empty array, and no script error. Numbers are low byte first, as the program's. The addresses are
  one program's: they change with every version, so a script checks the set's name first.

## What Aerosmith LE 1.15.0 needs (from the image)

- Program `games/aerosmith_le/game` (6 MB, stripped: no `.symtab`, so the device tables Spike 1
  read by name must be found by pattern), `image.bin` (1.08 GB), node firmware `*.hex` (coil4node,
  pinnode, node4, tmc2590/tmc5041 steppers, ws2812/hdmi_ws2812 LED strings, magsensor, lcdnode),
  `assets/lcd` (922 `.asset` QuickTime clips, H.264 Constrained Baseline 1360x768 at 30 fps, some
  with AAC-LC; 240 `.radium` scenes), `assets/nuk` (fonts, PNGs).
- 22 of the root partition's libraries (7.5 MB) beside the eight the host provides.
- **1.16.0 and the Pro** (2026-11-27). `aero_116h` (LE 1.16.0) is a clone of `aero_115h`: the same
  device tables (104 switches, 23 coils, 185 LEDs; only the TICKET DISPENSER is numbered 35, was 0,
  the solenoid order the same) and boards (1, 8, 9, 10), root files and kernel; its own program and
  conagent, node firmware 1.33 (1.15: 1.19) with two files more (coil4_lednode, ws2812pinnode):
  44 ROMs. The Pro, `aero_115` and `aero_116` (folder `aerosmith`, AEROSMITH PRO; the downloads
  without `_le` in their names), has its own program and conagent, the other ROMs its version's
  LE's, and no mini playfield: boards 1, 8, 9 only (93 switches, 19 coils, 161 LEDs), no upper
  left flipper (13, EOS 14, coil 8), control gate (23), centre drop target (24, 25; 55), U/P
  orbits (43, 44), exit (60), targets (64-68) or their lamps (48-50, 114-128, 135, 156-160).
  Switch 63 is its RIGHT RAMP EXIT (the LE's RIGHT RAMP ENTER, the same input), lamp 155 its UPPER
  RAMP FLASH (the LE's 161, the same channel); TOP SCOOP FLASH (148) is its own. The cabinet
  numbers are the LE's, so `spike2.vbs`'s `aero` case serves it; its upper left flipper key closes
  a switch 13 the Pro has not got.
  lptest, all three: Guided Setup (the CPU board's 101 on: door 123, Minus 111, Select 109; it comes
  up after the attract starts), then 4 coins on 76 and START 73: GAME ON (33), the trough once, BALL
  1 and the song pick; the left flipper button (9) fires coil 3, the upper left leaf (13) coil 8 on
  the LE and nothing on the Pro; 53-59 fps.

## Next

1. The VPX tests of D&D, Bond and King Kong: Bond's reels (no re-homing; the end-of-ball bonus),
   D&D's dragon moving on each command, King Kong's switches with event-driven reads, the
   cabinet speaker, no "Game validation error" after a few idle minutes.
2. The ROM set builder for users is done (2026-10-13, `scripts/spike2/Build ROM set.cmd`, see
   "PinMAME"): from Stern's downloads it gives the same five sets as `make_romset.py` (every file
   name, size and CRC compared), and PinMAME runs each.
3. The toy box's limit motor; the DMD-emulation layer the game draws its system messages on (e.g.
   "CHECK POWER DISTRIBUTION BOARD") is not drawn yet.

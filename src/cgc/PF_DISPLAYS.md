# Pulp Fiction's displays

What the game puts on its score displays, how it sends it, and what PinMAME shows. Found from the
program (`pin` 1.02) and from `PF_DISPLOG=1` recordings of attract mode and play.

## The hardware

- Four 7-digit displays, two to a row: 1 and 2 on top, 3 and 4 below. Each row reads as one 14-character
  line, and text scrolls across both displays of a row.
- A fifth display for credits and ball. The program sends it 7 digits like the others; only digits 5-4
  (credits) and 1-0 (ball) are on the board.
- Each digit has 16 segments, with split top and bottom bars, plus a comma: 17 elements. In PinMAME the
  segments are `CORE_SEG16S`, and the commas are lamps 226-253 (see `PF_LAMPS.md`).

## How the program sends them

Each 17-byte block in the controller packet is one of these:

| Block | What it is |
| --- | --- |
| `0x30` + display | The whole display: 7 digits of 16 segment bits, high byte first, digit 0 rightmost, then one byte of commas (bit n is digit n's) |
| `0x10` + n | n queued 4-byte commands |

The queued commands:

| Command | What it does |
| --- | --- |
| `0x60`+d, digit × 2 + comma, segments high, low | Sets one digit of display d. Digit 0 is the rightmost |
| d, value high, middle, low (d = 1-5) | Display d shows a 24-bit number. The display board formats it: right-aligned, a comma after every third digit |
| `0x88`+d, `c2 44 08` | Sent once per display at power-up. Set-up; nothing is drawn |

The program's display code builds these at 0xb458 and 0xafa0, and the queue at 0xc090.

Scrolling text uses the per-digit commands alone: while it scrolls, the program stops refreshing the
whole display. The digit is the second byte shifted right by one, not a bit mask. Reading it as a bit
mask put scrolling characters on the wrong digits; this was fixed on 2026-11-08.

The number command shows "REPLAY AT"'s value: 2,500,000 as `04 26 25 a0`. The program blinks the value
by sending the number and a blank display in turn, about 5 times a second.

## Characters and effects

The font is 128 32-bit entries at 0x7e358, one per ASCII code; the low 16 bits are the segments. Several
characters share a pattern: `1` and `!`, `0` and `O`, `5` and `S`, `)` and `]`.

The game's bits: 15 and 14 are the top bar's left and right halves, and 11 and 10 the bottom bar's. 13
and 12 are the right side, upper and lower, and 9 and 8 the left side. 7 and 6 are the middle bar's
left and right. 5 and 3 are the upper diagonals and 2 and 0 the lower ones; 4 and 1 are the centre
line's top and bottom. `pf_seg16s` in `src/wpc/cgcpf.c` maps them to `CORE_SEG16S`.

Not every pattern is a character. The program's display objects (`display_initialize_segani` at
0x20244, `display_segani_update`) play segment animations, and some mask a text frame
(`frameMaskOverlay`). Recordings of attract mode and of a game had these:

- `ffff`, every segment lit, and `00ed`, the diagonals and centre line: a flash and a burst.
- `ff00` and `cc00` in turn on all 28 digits, 81 ms each, odd and even digits out of step: boxes that
  chase along both rows.
- Single letters of PULP FICTION, each lit for about 80 ms at its own place.
- Pairs of complements such as `a280` and `5140`: a character's segments split into two halves, shown
  in turn. See below.

### Text shown as two halves

The program shows some text as two halves of each character's segments, one half at a time. Each half
is on for two of the program's 16 ms frames, so a segment is lit for 32 ms and dark for 32 ms. It does
this to:

- the words a scrolling message stresses: in SHOOT PAWNSHOP TO START FRENZY, the last two words, for as
  long as they are on the display, scrolling included;
- a line that pulses: PLAY in the attract credits, 0.4 s in halves and 0.5 s whole, in turn.

In a game of three balls, 5% of the lit digit time was a half.

A digit looked at once a 60 Hz frame holds one half or the other, which reads as broken segments. This
was the garbled text in play, fixed on 2026-11-14 in `src/wpc/cgcpf.c`:

- The driver looks at the displays every millisecond and writes the segments to PinMAME's physical
  outputs (`CORE_MODOUT_SEG0`, 32 digits of 16) as LEDs. PinMAME sums them as the eye does. A client
  that reads those outputs, as VPX's PinMAME plugin does, gets both halves at 30% to 46% brightness,
  and steady text at full brightness.
- `coreGlobals.segments`, for clients that take segments as on or off, holds both halves while a
  digit's two halves alternate (`pf_digit_shown`). A text that scrolls in halves still shows one half
  for one frame at each step.

That the machine's display reads as whole, dimmed characters is the LED model's answer, not something
seen on a machine.

## Attract mode

The program's attract pages are a table at 0xeee0:

- `AttractTitlePageProc`
- `AttractReplayPageProc`
- `AttractCoinPageProc`
- `AttractHSPostGameProc`
- `AttractHSPageProc`
- `AttractStillLoadingPageProc`
- `gameVolumeSetProc`
- `AttractCustomPageProc`

A second table, at 0xf35c, holds the attract shows: `AttractDisplayProc`, `AttractPulpProc`, Arrow,
Gun, Inline, Jet, Captive, Royale, Targets, Locks, ModesComplete, Kahuna and Sweep.

One cycle as recorded. Pages scroll in and out; each shows for about 3 s:

| Page | Top row | Bottom row |
| --- | --- | --- |
| Power-up | WELCOME TO | PULP FICTION |
| Credits | CREDITS 2 2/4 | PRESS START (alternating) |
| Grand champion | GRAND CHAMP | MDR 2,400,000 |
| High scores, 4 pages | HIGH SCORES | 1) GNP 2,100,865 … 4) DDT 1,600,000 |
| Replay | REPLAY AT | 2,500,000, blinking (the number command) |
| Mode champion, one per cycle | BEST BOOGIE / BEST PANIC / BEST ROLL SC | VIN / ZED / Q T 1,500,000 |
| Credits scroll | PLAY MECHANIX AND CHICAGO GAMING | |

Between pages every display shows `00`. The names and scores come from the FRAM.

## In play

A game of three balls, recorded with `PF_DISPLOG=1` and played by `cgc_lptest` (`--on` serves the ball:
the trough's coil empties the trough's last switch and fills the shooter lane's):

- Display 1 holds player 1's score, blinking while the ball waits in the shooter lane.
- Displays 3 and 4 scroll the info line, one place every 110 ms: SHOOT PAWNSHOP TO START FRENZY. They
  also show BALL SAVED and KAHUNA BONUS.
- The bonus, after the ball drains: BONUS POINTS on displays 3 and 4, and display 2 counts up with the
  number command, one value per command, from 1,000 to 160,000 in steps of 1,000. Then display 4 shows
  X2 to X8 as display 2 goes from 320,000 to 1,280,000.
- No queued command appeared other than the per-digit and number ones.

## Not worked out yet

- Which segment animations exist and what starts them: the program's display objects and their
  scripts (`gameFXInfoScroll`, `gameScoreSweepProc`, `gameFXMPHDisplay`, `gameFXWizardDisplay`).
- The info scroll's other messages, and the displays in modes and multiball: the recorded game reached
  neither.

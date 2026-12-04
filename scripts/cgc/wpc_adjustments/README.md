# Williams adjustments of mm_10, afm_11 and mb_106b

These are the stock Williams ROMs that the CGC remakes run in emumm: `mmr_300` runs `mm_10`, `afmr_100` runs `afm_11`
and `mbr_103` runs `mb_106b`. The remake driver exposes the 6809's 64 KB at 0x0000-0xFFFF, so a 6809 address here is
also the address in the remake's memory.

`<rom>.json` holds every operator adjustment the ROM's tables define, as nvram-maps 0.9 descriptors.
Each file is a drop-in `adjustments` object with five sections: A.1 Standard, A.2 Feature, A.3 Pricing, A.4 H.S.T.D.
and A.5 Printer. `start` is a decimal 6809 address, which is also the offset in the NVRAM.

| ROM | A.1 | A.2 | A.3 | A.4 (system + game) | A.5 | Total | Score scale |
|---|---|---|---|---|---|---|---|
| mm_10 | 33 | 41 | 31 | 14 + 15 | 9 | 143 | 1,000,000 |
| afm_11 | 33 | 33 | 31 | 14 + 7 | 9 | 127 | 100,000,000 |
| mb_106b | 34 | 35 | 31 | 14 + 6 | 9 | 129 | 1,000,000 |

For mm_10, upstream's A.1 (33 items) and A.2 (41 items) are copied exactly. Everything else is new.

## What the ROM holds

All four ROMs read (cc_13 was the second check against upstream) share one structure.

**Directory.** The fixed page holds a directory of `[hi lo page]` pointers. Each pointer leads to a
`[count_hi count_lo size]` header, and the table follows it. The entries are, in order:
- the system adjustment rows (mm 0x8246, afm 0x823A, mb 0x824C);
- the game (A.2) rows, in the next entry;
- four language copies (English, German, French, Spanish) of each name list. The game's A.2 names are the group just
  before the system's names, and English is the first copy.

**Adjustment row.** Each row is 12 bytes: `default(2) min(2) max(2) list(3) display(3)`.
- `list` is `[hi lo page]` of a choice list of 16-bit message IDs. When its page byte is 0, the field is `00 step 00`
  instead.
- `display` is the far address of the menu routine that shows the value.
- Row 0 is a null row.

| Item | mm_10 | afm_11 | mb_106b |
|---|---|---|---|
| System rows | 39:49BE, 87 rows | 39:49BE, 87 rows | 39:49BE, 88 rows (adds Allow Chase Ball) |
| Game rows | 3B:6A49, 56 rows | 3B:6778, 40 rows | 37:756C, 41 rows |

**Score items.** The game supplies its own rows for Backup Champion, Backup HSTD 1-4, Replay Start, Replay Boost and
Replay Level 1-4. They are ten rows in that order, found by their display routines (mm 3A:7C25, afm 3A:7BBC,
mb 28:793C). These rows give the real BCD ranges. The system rows hold placeholders.

**Messages.** The system's message lookup routine (mm 0xA368) is
`tfr x,d / tsta / bmi / ldx #<game dir> ... ldx #<sys2 dir> / bita #$40 / ... ldx #<sys dir> / anda #$3f`.
- A game ID has bit 15 clear and indexes the game table with all 15 bits.
- A system ID uses bits 0-13. Bit 14 picks the second system table.
- Each dir holds four language pointers.

**NVRAM layout.** This is the layout upstream described, now with the counts:

| Words | Content |
|---|---|
| block + 0 | First word of the Adjustments checksum16 block |
| block + 2n | System row n (1..nsys) |
| block + 2(nsys + 1) + 2n | Game row n |
| Next words | Spare words with no row: afm_11 has 1, mb_106b has 4 (all 0 at the factory) |
| Last word | The checksum |

A 1-byte (enum) item is the low byte of its word. The blocks are mm 7049-7340, afm 7031-7292 and mb 6941-7212.
In the factory RAM, each block's checksum is valid.

## Where each field comes from

| Field | Source |
|---|---|
| `start`, `length` | The layout above, from the ROM row counts |
| `label`, `values` | The ROM's English name lists and choice lists. Title case follows upstream: the rule reproduces all 74 upstream mm_10 labels exactly. |
| `min`, `max` | The ROM row. Score items use the game's override rows, decoded as BCD. |
| `default` | The factory RAM. PinMAME (`cgc_lptest`, the cgc-wpc-remakes DLL) booted each stock set from blank NVRAM (country USA), and `--dump-memory` read 0x0000-0x2FFF. |
| `special_values`, `suffix` | The display routine (see below). |
| `scale` | The Grand Champion's factory score divided by the Backup Champion's factory value. MM gives 52,000,000 / 52, AFM 7,500,000,000 / 75, MB 150,000,000 / 150. |
| A.1 of afm_11 / mb_106b | Upstream's mm_10 descriptors, matched by ROM name (`Allow Chase Ball` from cc_13). Each keeps its own address, range, default and scale. |

**How a display routine was read.** A small 6809 disassembler finds
three patterns:
- `cmpu #K` + `bhi`/`bcs`/`bne` + `ldx #<msg>` + a far print: a text for the values at or below K, at or above K, or
  equal to K.
- `leau -k,u` + the zero helper: OFF at the value k.
- The number's format message, for example `%U MINUTES`. A format starting `%x` means a BCD count.

Run against mm_10, it reproduces every upstream special value and suffix, apart from upstream's casing of the system
texts.

## Checks run

- **Defaults.** Every default equals the factory RAM: 0 differences in all three ROMs.
- **Placement.** Every game row's ROM default sits exactly at its computed word: 56/56, 40/40, 41/41 and 20/20
  (cc_13). Off by one word, only 4-17 match.
- **Upstream checker.** `check-wpc-adjustments.py` reports 0 problems on each upstream map with these sections
  (parity, block, overlap and range).
- **Independent agreement.** Upstream's `game_state.free_play`, `max_credits` and `ball_count` were compiled
  separately, and they land on A.3 Free Play, the low byte of A.3 Maximum Credits and the low byte of A.1 Balls Per
  Game in all three ROMs.

## Not confirmed on screen (flagged in `_notes` where it applies)

- **A.3, A.4 and A.5 item numbers** follow the ROM table order. The menus were not walked: `cgc_lptest` saves only
  video displays, not the WPC DMD. The menu hides some items depending on other settings, such as the custom pricing
  items.
- **Game champion rows in A.4.**
  - mm_10: upstream's walk found rows 38-52 missing from A.2. They are placed in A.4 as 15-29, after the system's 14
    items.
  - afm_11 (rows 34-40) and mb_106b (rows 34-39): the champion, credits and backup rows were placed in A.4 the same
    way, by name.
  - Each of these items has a note with its game table row.
  - afm_11 row 40 `Backup R. Univ.` has a ROM range of 0-0 (a placeholder).
- **Buy Extra Ball / Buy In Count** (afm A.2 01-02, mb A.2 40-41) are hidden on mm_10 per upstream. They are noted, but
  their menu visibility was not checked on these games.
- **afm_11 Replay Boost.** `AUTO` at the step value comes from upstream (mm_10, cc_13). afm_11's system build uses
  another display routine for it.
- **Other display formats.**
  - Money items (`%Y`) are stored in hundredths of the currency unit; the factory value 25 with coin door
    `25-$1.00-25` fits that.
  - Coin Meter Units (`%IY`) and Collection Text (a message number; its special_values give the names) are noted.
  - Game Pricing values are the ROM list in value order, not seen on screen.

## Disagreements with upstream mm_10 (upstream left unchanged)

- **A.2 37 Buy In Count.** Its display routine (3C:7031) shows `UNLIMITED` at 4. Upstream has no special_values for
  it. afm_11 and mb_106b have the same item with `{"4": "Unlimited"}`.
- **A.2 53-56 Battle Champ. 1-4.** The ROM shows them with the BCD score routine (43E6). Upstream has `int`. The range
  is 0-1, so both read the same.
- **Missing items.** Upstream has no A.3, A.4 or A.5, and no rows 38-52. All are added here.

## Use

`../wpc_memmap.py` merges these sections with pinmame-nvram-maps' stock map of the ROM and with CGC's own
menus into the remake's map. The tools that read the ROMs (a 6809 disassembler, the table and message readers,
the generator and the checks) are kept with the reverse-engineering notes, not in the repo.

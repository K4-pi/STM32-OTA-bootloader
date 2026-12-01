# STM32 OTA Bootloader

A dual-slot (A/B) OTA bootloader for **STM32F407** with CRC-verified firmware images,
power-cut-safe boot metadata and automatic rollback.

If an update is interrupted, corrupted, or the new firmware simply does not start, the
device falls back to the last working image instead of staying bricked.

The repository contains two projects:

| Folder                               | What it is                                                                      |
| ------------------------------------ | ------------------------------------------------------------------------------- |
| [`OTA-bootloader/`](OTA-bootloader) | The bootloader — decides which slot boots, verifies it, jumps to it            |
| [`test_OTA_app/`](test_OTA_app)     | A demo application, built for slot A or B, used to prove the boot/rollback flow |

`flash_test.sh` at the root builds both and programs everything over OpenOCD, so the
whole thing can be exercised on a real board in one command.

## Why

A classic bootloader overwrites the running application. If power drops mid-write, the
device is dead and needs a programmer to recover. This project avoids that by writing
to currently unused slot:

1. the new image goes to the **inactive** slot,
2. it is verified **before** being marked bootable,
3. the first boot after the switch is a **trial**,
4. firmware that fails to start is **rolled back** automatically.

## Boot flow

```
reset
  │
  ├─ read newest valid META record (ring buffer, CRC-checked)
  │     └─ none valid ──► stay in bootloader (device needs programming)
  │
  ├─ retry_count >= 3 ──► mark ROLLED_BACK, switch slot, retry
  │
  ├─ state == TRIAL ──► header valid? image CRC ok?
  │                        ├─ no  ──► retry_count++, try again next boot
  │                        └─ yes ──► retry_count++, jump to application
  │
  └─ state == CONFIRMED ──► jump to application
```

The application confirms itself once it is healthy by writing a `CONFIRMED` record.
Until it does, every boot counts as a trial — that is what makes the rollback possible.

## Memory map

| Region     | Sectors | Start          | Size   | Purpose                       |
| ---------- | ------- | -------------- | ------ | ----------------------------- |
| Bootloader | 0–2    | `0x08000000` | 48 KB  | this bootloader               |
| META       | 3       | `0x0800C000` | 16 KB  | ring of boot metadata records |
| Slot A     | 4–5    | `0x08010000` | 192 KB | application image A           |
| Slot B     | 6–7    | `0x08040000` | 256 KB | application image B           |

Sector 4 is 64 KB and sectors 5–7 are 128 KB each, so the slots are **not the same
size**. Both application linker scripts reserve `0x2FF00` (191.75 KB) after the header,
which keeps the maximum image size identical for A and B (`OTA_MAX_IMAGE_SIZE`).

## Firmware image format

The first `IMAGE_OFFSET` (`0x100`) bytes of each slot hold a header; the image itself
starts at `slot_base + 0x100`.

```c
typedef struct {
    uint32_t magic;    // 0x4F544131 "OTA1"
    uint32_t version;  // firmware version
    uint32_t flag;     // reserved
    uint32_t size;     // image length in bytes
    uint32_t crc;      // CRC32 of the image bytes
} app_header_t;
```

The header is written only after the whole image has been written and verified, so a
half-transferred image never has a valid header and is never booted.

`test_OTA_app/scripts/pack_image.py` produces this layout from a raw `.bin`, and
`corrupt_image.py` flips one payload byte while keeping the header intact — exactly the
failure the bootloader must catch.

## Boot metadata ring

Boot state lives in sector 3 as a ring of fixed-size records:

```c
typedef struct {
    uint32_t magic;        // "META"
    uint32_t active_slot;  // 0 = A, 1 = B
    uint32_t state;        // BLANK / TRIAL / CONFIRMED / ROLLED_BACK
    uint32_t retry_count;  // failed trial boots since the last switch
    uint32_t seq;          // monotonic; the highest valid seq wins
    uint32_t crc;          // CRC32 over the five fields above
} boot_meta_t;
```

Records are appended, never overwritten in place. Reading scans the sector and picks the
record with the highest `seq` whose CRC is valid. Two properties follow:

- **Torn writes are harmless.** A power cut during a write produces at most one record
  with a bad CRC, which is skipped. The previous record is still intact.

## Test application

`test_OTA_app` is a minimal HAL application with one job: make the current slot visible
and confirm the trial once it has survived for a while.

- **Slot A** blinks slowly (500 ms), **slot B** blinks fast (100 ms) — so you can see
  which slot the bootloader jumped to.
- After 10 toggles it writes a `CONFIRMED` record for its slot. If it resets before
  that, the retry counter increases and the bootloader eventually rolls back.
- The same `bootloader_lib.c` is compiled into the app for metadata access.

### Test scenarios

`flash_test.sh` accepts a few environment variables:

```bash
./flash_test.sh                        # good A + good B, META = trial on A
SLOT=B STATE=confirmed ./flash_test.sh # boot straight into slot B
CORRUPT=A ./flash_test.sh              # slot A fails CRC -> rollback to B
```

| Scenario                     | Expected result                                                                       |
| ---------------------------- | ------------------------------------------------------------------------------------- |
| `STATE=trial`, valid image | Bootloader jumps to the app; after 10 toggles the app confirms                        |
| `CORRUPT=A`                | CRC check fails, `retry_count` grows, after 3 attempts the bootloader switches to B |
| `STATE=confirmed`          | Immediate jump, no trial counting                                                     |
| No valid META                | Bootloader stays in its loop — device needs programming                              |

## Build

Requires `arm-none-eabi-gcc`, `make`, `python3` and `openocd`.

Bootloader:

```bash
cd OTA-bootloader
make            # build/OTA-bootloader.{elf,bin,hex}
```

Test application (both slots):

```bash
cd test_OTA_app
make both       # build/A/... and build/B/...
```

Flash everything and run a scenario:

```bash
./flash_test.sh
```

## How the pieces fit

- **`OTA-bootloader/Src/main.c`** — the boot state machine. It contains no flash or CRC
  code itself; it only decides what should happen next.
- **`OTA-bootloader/Src/bootloader_lib.c`** — flash erase/write, CRC32, the META ring and
  `vtor_jump()`. It is shared with the test app, which is how the app can confirm itself.
- **`OTA-bootloader/Inc/bootloader_lib.h`** — the contract: every address, size, state and
  struct the rest of the project depends on.

`vtor_jump()` disables interrupts, sets `SCB->VTOR` to the application's vector table,
loads MSP from it, re-enables interrupts and calls the reset vector.

## CRC

CRC-32 is computed by the **hardware CRC unit** of the STM32F4.
The unit consumes one 32-bit word at a time, MSB first, so words read from flash are
byte-swapped with `__REV()` to make the unit see bytes in memory order matching the
host-side packer. A trailing 1–3 bytes are zero-padded to a full word so images of any
length can be verified.

## Limitations

- **No transfer layer yet.** This repository implements boot, verification and rollback;
  images are currently placed into a slot by a programmer (OpenOCD). A UART/CAN receiver
  is the natural next step.
- **No signature.** CRC32 catches corruption and truncated writes,
  but it is not a signature, anyone who can write the slot can make a "valid" image. A
  production design needs an Ed25519/ECDSA signature and a key the application cannot
  read.
- **Metadata is not redundant.** Losing sector 3 means losing the boot state, the device
  falls back to "no valid META" and stays in the bootloader.

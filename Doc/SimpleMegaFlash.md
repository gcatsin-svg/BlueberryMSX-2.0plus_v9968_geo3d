# SimpleMega Flash v1.00

A standalone Flash programming utility for the MSX Simple Mega Flash
cartridge, using a Raspberry Pi and the RPMC cartridge slot board.

The utility accesses the physical cartridge directly through the MSX
bus. BlueberryMSX does not need to be running.

## Supported hardware

- Raspberry Pi with RPMC cartridge slot board
- MSX Simple Mega Flash cartridge
- SST39SF040A Flash memory
- Physical Flash capacity: 512 KiB (4 Mbit)
- Flash erase sector size: 4 KiB
- SRAM capacity: 8 KiB
- Expected Flash manufacturer/device ID: BF/B7

Project references:

- https://github.com/v9938/MSX_SimpleMegaFlash
- [RPMC hardware documentation](RPMC.md)

## Safety precautions

- Shut down the Raspberry Pi and disconnect power before inserting
  or removing cartridges or changing cartridge switches.
- Do not run BlueberryMSX or another MSX bus utility simultaneously.
- Back up the Flash and SRAM before programming.
- Check the physical switch positions before every operation.
- Use a stable power supply.
- Do not interrupt an active Flash programming or erase operation.
- Do not automatically retry failed programming operations.
- This utility is intended for Simple Mega Flash cartridges.
  Do not use it with unrelated cartridge hardware.

## Cartridge switch settings

### SW1: ROM capacity

| Position | Setting | Logical capacity |
| --- | --- | --- |
| Right | 1 Mbit | 128 KiB |
| Left | 2 Mbit | 256 KiB |
| Center | 4 Mbit | 512 KiB |

### SW2: Mapper

| Position | Mapper |
| --- | --- |
| Right | ASCII8 |
| Center | ASCII16 |
| Left | KONAMI8 |

Switch positions refer to the orientation used during development
and testing. Confirm the board orientation before changing switches.

### Supported combinations

| Mapper | Capacity argument | ROM capacity | Bank size | Banks |
| --- | --- | --- | --- | --- |
| ASCII8 | 1m | 128 KiB | 8 KiB | 16 |
| ASCII8 | 2m | 256 KiB | 8 KiB | 32 |
| ASCII8 | 4m | 512 KiB | 8 KiB | 64 |
| ASCII16 | 1m | 128 KiB | 16 KiB | 8 |
| ASCII16 | 2m | 256 KiB | 16 KiB | 16 |
| ASCII16 | 4m | 512 KiB | 16 KiB | 32 |
| KONAMI8 | 4m | 128 KiB | 8 KiB | 16 |

KONAMI8 requires SW1 in the center position (4 Mbit).
Its accessible logical ROM capacity is 128 KiB.

To back up the entire physical 512 KiB Flash, use ASCII8 or ASCII16
with the 4 Mbit setting.

## Command syntax

    sudo ./simplemega-flash SLOT MAPPER CAPACITY COMMAND [FILENAME]

Mapper arguments:

- ascii8
- ascii16
- konami8

Capacity arguments:

- 1m
- 2m
- 4m

Slot 0 selects the first RPMC cartridge slot.
Slot 1 selects the second RPMC cartridge slot.

The primary development and validation tests were performed using
slot 0.

The legacy command syntax without mapper and capacity arguments
defaults to ASCII8 / 4 Mbit.

## Standard commands

| Command | Description |
| --- | --- |
| probe | Identify Flash and confirm ROM mode restoration |
| bank-test | Display bank headers and FNV-1a hashes |
| detect-test | Detect mapper and capacity |
| dump FILE | Read the selected logical ROM area |
| sram-dump FILE | Read and verify the 8 KiB SRAM |
| plan FILE | Display the Flash programming plan |
| verify FILE | Compare Flash against a ROM image |
| write FILE | Program Flash and perform full verification |

Dump commands do not overwrite existing output files.

The probe, detection, dump, plan and verify commands do not program
or erase Flash. They do issue mapper and Flash identification commands.

## Recommended workflow

The following examples assume:

- SLOT: 0
- SW1: Center (4 Mbit)
- SW2: Center (ASCII16)

### 1. Detect the cartridge

    sudo ./simplemega-flash 0 ascii16 4m detect-test

Expected result:

    Detected: ASCII16 / 4Mbit
    Requested: ASCII16 / 4Mbit
    DETECT TEST: PASS

### 2. Identify the Flash

    sudo ./simplemega-flash 0 ascii16 4m probe

Expected Flash ID:

    Manufacturer ID : BF
    Device ID       : B7

### 3. Back up Flash and SRAM

    sudo ./simplemega-flash 0 ascii16 4m dump backup.rom
    sudo ./simplemega-flash 0 ascii16 4m sram-dump backup-sram.bin

Verify the Flash backup:

    sudo ./simplemega-flash 0 ascii16 4m verify backup.rom

Record checksums:

    sha256sum backup.rom backup-sram.bin

Keep backup files in a safe location.

### 4. Review the programming plan

    sudo ./simplemega-flash 0 ascii16 4m plan game.rom

The plan displays unchanged sectors, sectors requiring programming,
sectors requiring erasure, and the number of bytes to program.

### 5. Program the cartridge

    sudo ./simplemega-flash 0 ascii16 4m write game.rom

The write command modifies Flash immediately after successful
preflight checks. There is no interactive confirmation prompt.

### 6. Independently verify the result

    sudo ./simplemega-flash 0 ascii16 4m verify game.rom

Successful verification reports:

    Mismatch bytes: 0
    VERIFY: OK

### Other mapper examples

ASCII8 / 4 Mbit:

    sudo ./simplemega-flash 0 ascii8 4m plan game.rom
    sudo ./simplemega-flash 0 ascii8 4m write game.rom
    sudo ./simplemega-flash 0 ascii8 4m verify game.rom

KONAMI8 / 4 Mbit switch setting:

    sudo ./simplemega-flash 0 konami8 4m plan game.rom
    sudo ./simplemega-flash 0 konami8 4m write game.rom
    sudo ./simplemega-flash 0 konami8 4m verify game.rom

Set the physical switches appropriately before using these commands.

## ROM image handling

ROM images must contain at least one byte and must not exceed the
selected logical ROM capacity.

Smaller images are padded with FF bytes to the logical ROM capacity.

IMPORTANT: Programming a smaller ROM does not preserve the existing
data beyond the end of that ROM. The remaining logical ROM area is
also updated to FF.

The utility does not convert ROM mapper formats.

## Flash programming algorithm

Programming is performed in 4 KiB sectors.

- Identical sectors are skipped.
- Changed sectors that are completely erased are programmed directly.
- Changed sectors containing non-FF data are erased and reconstructed.
- Each erased sector is checked for FF bytes.
- Each programmed byte is checked using DQ6 completion polling.
- Each modified sector is verified.
- The complete logical ROM area is verified against the original
  in-memory ROM image after programming.

The conservative erase policy avoids programming additional data
into previously used sectors without first erasing them.

KONAMI8 writes overlapping the bank register address range are
handled by reselecting the target bank before completion polling.

## Automatic preflight checks

Normal operations use Flash AUTOSELECT mode to distinguish ROM
windows from SRAM windows and identify the mapper and capacity.

The requested mapper and capacity must match the detected hardware.

This detection method was tested with both programmed and completely
erased Flash contents.

Unexpected Flash IDs, detection errors and configuration mismatches
cause the operation to stop.

## Flash completion polling

The utility checks the SST39SF040A DQ6 toggle bit using five
consecutive reads.

After DQ6 becomes stable, the final two reads must match the
expected data.

If completion cannot be confirmed within the polling limit, the
utility stops issuing Flash commands.

The polling limit is iteration-based, not a strict wall-clock
timeout. A hardware WAIT signal that remains asserted can still
block a low-level MSX bus access.

After a timeout, allow the Flash operation to finish before
power cycling. Inspect the cartridge contents before retrying.

## SRAM protection and verification

SRAM is read without intentionally writing SRAM data.

The complete 8 KiB SRAM is read twice, with a 100 ms interval
and independent bank selection.

If the two reads differ, the operation fails without creating
an output file.

If both reads contain only FF bytes, the following additional
diagnostic stages are performed:

1. Additional 600 ms idle wait.
2. Flash identification and ROM mode restoration.
3. Hardware reset.
4. GPIO reinitialization.
5. BCM2835 library reinitialization.

The reset and reinitialization stages include an additional
600 ms wait and renewed preflight checks.

If non-FF data appears during any stage, the original all-FF
result is rejected and no output file is created.

If all stages still return FF, the utility saves the data with
an explicit warning that it remains unconfirmed.

A genuinely blank SRAM cannot always be distinguished from
a persistent SRAM read failure.

Do not treat an unconfirmed all-FF dump as a reliable backup.

## Startup stabilization

A 600 ms stabilization delay is applied after MSX bus initialization.

This delay substantially improved detection stability during
hardware testing.

Intermittent SRAM read failures were nevertheless observed
after successful preflight checks.

An actual all-FF SRAM failure was captured during final v0.30a
testing. The data became readable after the additional 600 ms
idle diagnostic stage, without a hardware reset.

The incorrect dump was rejected. A subsequent independent
SRAM dump matched the original backup byte for byte.

The electrical root cause has not been conclusively identified.

## Development diagnostics

The following commands are retained for hardware investigation:

| Command | Description |
| --- | --- |
| mapper-test | Legacy mapper window test |
| capacity-test | Legacy ASCII8/ASCII16 capacity test |
| id-test | Flash identification diagnostics |
| sram-test | ASCII16 SRAM selection diagnostics |
| detect-loop-test | 500 detection iterations |
| detect-reset-loop-test | 500 hardware reset iterations |
| detect-reinit-loop-test | 500 GPIO reinitializations |
| detect-library-loop-test | 500 BCM2835 reinitializations |
| detect-sram-start-test | SRAM-selected startup diagnostics |

Legacy detection tests may depend on ROM contents and may not
identify completely erased Flash correctly.

Use detect-test for normal mapper and capacity identification.

Experimental timing and recovery environment variables are
intended for development only. Leave them unset during normal use.

## Destructive development tests

The following commands modify Flash contents and are not required
for normal cartridge programming:

| Command | Description |
| --- | --- |
| test-program | Program A5 at the final logical ROM byte |
| test-erase | Erase the final logical ROM sector |
| test-overlap | KONAMI8 overlapping bank register program test |

The test-program command requires a blank final sector.

The test-erase command requires the expected test pattern.

The KONAMI8 test-overlap command programs B5 at physical offset
01EFFFH and requires a blank target sector.

These commands should only be used on backed-up test cartridges.

## Exit status

| Code | Meaning |
| --- | --- |
| 0 | Operation completed successfully |
| 1 | Error, mismatch or rejected operation |
| 2 | Flash completion timeout |

An unconfirmed all-FF SRAM dump can return 0 with a warning.
Always inspect the output messages as well as the exit status.

A failed Flash dump may leave an incomplete output file.

## Building from source

Build the included BCM2835 library if necessary:

    cd bcm2835-1.68
    ./configure
    make
    cd ..

Build the standalone utility from the repository root:

    gcc -O2 -Wall \
        -DSIMPLEMEGA_TIMING_TEST \
        -I bcm2835-1.68/src \
        -I Src/IoDevice \
        -include tools/simplemega-bus-compat.h \
        tools/simplemega-flash.c \
        Src/IoDevice/MsxBusPi.c \
        bcm2835-1.68/src/libbcm2835.a \
        -pthread \
        -o simplemega-flash

The timing-test build retains the development diagnostic options.
Additional timing delays are disabled by default.

The utility does not require SDL or the emulator executable.

## Hardware validation

Development and validation were performed on a Raspberry Pi 4
with an RPMC slot board and a Simple Mega Flash cartridge.

Validation included:

- All seven supported mapper/capacity combinations.
- Random 512 KiB Flash image programming and verification.
- Random 128 KiB KONAMI8 image programming and verification.
- Completely erased Flash detection.
- Incorrect mapper/capacity rejection.
- Single-byte programming and sector erase.
- KONAMI8 overlapping bank register programming.
- Unchanged image programming without unnecessary erasure.
- Preservation of Flash outside the KONAMI8 logical ROM area.
- SRAM preservation throughout Flash programming tests.
- Actual cartridge boot tests using ASCII8, ASCII16 and KONAMI8.
- 1,100 successful detection tests with startup stabilization.
- 100 consecutive successful KONAMI8 SRAM dumps in v0.30a.
- 15 successful v0.30a diagnostic and integration mock tests.
- Actual all-FF SRAM failure detection and invalid dump rejection.
- Final full 512 KiB Flash verification.
- Final full 8 KiB SRAM verification.

These results apply to the tested hardware. They do not guarantee
identical behavior on every cartridge or Raspberry Pi configuration.

## Acknowledgements

Thanks to the MSX Simple Mega Flash project, the original
BlueberryMSX developers, and the RPMC hardware developers.

SimpleMega Flash uses the existing BlueberryMSX MSX bus
implementation and the BCM2835 GPIO library.

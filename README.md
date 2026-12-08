# isplsidump v0.90 -- source

Lattice ispLSI 1000 / 1000E (ispLSI 1016, 1024, 1032, 1048, 1048C, 1016E, 1032E, 1048E) fuse map decompiler
by Darksoft. Reads one JEDEC fuse file and writes an ABEL-HDL design that ispLEVER Classic compiles back into
the same part, every signal on its original pin.
Built for arcade PCB preservation. Use at your own risk.

## Commands

```
isplsidump <file.jed> <out dir> [--part <part>] [--name <module>]
                                                    <out dir>/<module>.abl, .locks, .clocks, .protect, .v,
                                                    REPORT.txt
isplsidump --selftest                               built-in checks
isplsidump --version

Exit codes: 0 decoded, 2 refused by name (the reason is in REPORT.txt), 1 usage or error.
```

Examples:

```
isplsidump chip.jed out                             out/dec.abl, dec.locks, dec.clocks, dec.protect, dec.v, REPORT.txt
isplsidump chip.jed out --name u12                  out/u12.abl, u12.locks, u12.clocks, u12.protect, u12.v
isplsidump chip.jed out --part ispLSI1032E-70LJ84   a read-back with no part name in it
isplsidump chip.jed boards/cpu/u12 --name u12       the folder is made when it does not exist
isplsidump --selftest
```

- **`<module>.abl`** is the ABEL-HDL source: one equation per pin and per node, product terms as the fuses hold them.
- **`<module>.locks`** is the pin-lock list, one `signal pin` per line: placement hints for the vendor fitter.
- **`<module>.clocks`** is the clock list, one `node line` per line (CLK1, CLK2, IOCLK0, IOCLK1): placement hints
  for the vendor fitter.
- **`<module>.protect`** is the protect list, the nodes whose equations must stay as written: placement hints for
  the vendor fitter.
- **`<module>.v`** is a Verilog model of the decoded logic, without delays; `xreset` is the device reset pin
  (active low).
- **`REPORT.txt`** lists what was read and the warnings. For a refused file it holds `REFUSED <name>` and one
  line of detail, and no other file is written.
- **--selftest** decodes 24 built-in designs, all dies, and compares the output.
- **--version** prints the version.

The part comes from the file: the `PART NAME` line of the JEDEC header. `--part` names it when the file does
not. A JEDEC file read back from a programmer usually has no part name: give `--part`. `<module>` defaults to
`dec`.

The banner `isplsidump v0.90 by Darksoft. Use at your own risk.` goes to standard error on every run.
In the output `P<n>` is package pin n, `N_<glb>_O<n>` is output n of GLB `<glb>` and `N_IO<n>` is the input
register or latch of I/O cell n. The device reset pin clears every register and is not written in the ABEL
source.

## Supported devices

| die | package | part name |
|---|---|---|
| 1016 | 44 PLCC | ispLSI1016-60LJ44 |
| 1016 | 44 JLCC | ispLSI1016-60LH44/883 |
| 1016 | 44 TQFP | ispLSI1016-60LT44 |
| 1024 | 68 PLCC | ispLSI1024-60LJ68 |
| 1024 | 68 JLCC | ispLSI1024-60LH68/883 |
| 1024 | 100 TQFP | ispLSI1024-60LT100 |
| 1032 | 84 PLCC | ispLSI1032-60LJ84 |
| 1032 | 84 CPGA | ispLSI1032-60LG84/883 |
| 1032 | 100 TQFP | ispLSI1032-60LT100 |
| 1048 | 120 PQFP | ispLSI1048-50LQ120 |
| 1048C | 128 PQFP | ispLSI1048C-50LQ128 |
| 1048C | 133 CPGA | ispLSI1048C-50LG133/883 |
| 1016E | 44 PLCC | ispLSI1016E-80LJ44 |
| 1016E | 44 TQFP | ispLSI1016E-80LT44 |
| 1032E | 84 PLCC | ispLSI1032E-70LJ84 |
| 1032E | 100 TQFP | ispLSI1032E-70LT100 |
| 1048E | 128 PQFP | ispLSI1048E-50LQ128 |
| 1048E | 128 TQFP | ispLSI1048E-50LT128 |

The other speed grades of a listed package are accepted under their own part names.
Other parts are refused by name (`DIE_NOT_IN_SCOPE`, `PACKAGE_NOT_SUPPORTED`).
Pull-up and slew fuses: listed in the report, not decoded.

## Source and build

    src/isplsi.c          the program
    src/tables_1000.h     device tables
    src/selftest_1000.h   the designs embedded for `--selftest`
    build.sh              the build

    ./build.sh
    build/isplsidump --selftest

Needs a C99 compiler. C library only. Also builds `isplsidump.exe` (64-bit) when `x86_64-w64-mingw32-gcc` (mingw-w64)
is installed.

## License

GPL-3.0-or-later. Copyright (C) DARKSOFT. See `LICENSE`.

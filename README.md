# isplsidump v0.97 -- source

Lattice ispLSI 1000 / 1000E (ispLSI 1016, 1024, 1032, 1048, 1048C, 1016E, 1032E, 1048E) and ispLSI 2000 /
2000E / 2000VE / 2000VL (ispLSI 2032, 2064, 2096, 2128, 2192) fuse map decompiler by Darksoft. Reads one JEDEC
fuse file and writes an ABEL-HDL design that ispLEVER Classic compiles back into the same part, every signal
on its original pin.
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
- **`<module>.locks`** is the pin-lock list, one `signal pin` per line: placement hints for the fitter.
- **`<module>.clocks`** is the clock list, one `node line` per line (CLK1, CLK2, IOCLK0, IOCLK1): placement hints
  for the fitter.
- **`<module>.protect`** is the protect list, the nodes whose equations must stay as written: placement hints for
  the fitter.
- **`<module>.v`** is a Verilog model of the decoded logic, without delays; `xreset` is the device reset pin
  (active low).
- **`REPORT.txt`** lists what was read and the warnings. For a refused file it holds `REFUSED <name>` and one
  line of detail, and no other file is written.
- `REPORT.txt` shows the user electronic signature (`UES`) when the file carries one; for one that holds the
  fuse checksum it says whether it matches.
- Open-drain outputs are written as `PLSI PROPERTY` lines in the ABEL source and listed in `REPORT.txt`.
- **--selftest** decodes 59 built-in designs, all dies, and compares the output.
- **--version** prints the version.

The part comes from the file: the `PART NAME` line of the JEDEC header. `--part` names it when the file does
not. A JEDEC file read back from a programmer usually has no part name: give `--part`. `<module>` defaults to
`dec`.

The banner `isplsidump v0.97 by Darksoft. Use at your own risk.` goes to standard error on every run.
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
| 2032A | 44 PLCC | ispLSI2032A-110LJ44 |
| 2032A | 44 TQFP | ispLSI2032A-110LT44 |
| 2032A | 48 TQFP | ispLSI2032A-110LT48 |
| 2032E | 44 PLCC | ispLSI2032E-110LJ44 |
| 2032E | 44 TQFP | ispLSI2032E-110LT44 |
| 2032E | 48 TQFP | ispLSI2032E-110LT48 |
| 2032VE | 44 PLCC | ispLSI2032VE-110LJ44 |
| 2032VE | 44 TQFP | ispLSI2032VE-110LT44 |
| 2032VE | 48 TQFP | ispLSI2032VE-110LT48 |
| 2032VE | 49 BGA | ispLSI2032VE-110LB49 |
| 2032VL | 44 PLCC | ispLSI2032VL-110LJ44 |
| 2032VL | 44 TQFP | ispLSI2032VL-110LT44 |
| 2032VL | 48 TQFP | ispLSI2032VL-110LT48 |
| 2032VL | 49 BGA | ispLSI2032VL-110LB49 |
| 2064A | 100 TQFP | ispLSI2064A-100LT100 |
| 2064A | 84 PLCC | ispLSI2064A-100LJ84 |
| 2064E | 100 TQFP | ispLSI2064E-100LT100 |
| 2064VE | 100 BGA | ispLSI2064VE-100LB100 |
| 2064VE | 100 TQFP | ispLSI2064VE-100LT100 |
| 2064VE | 84 PLCC | ispLSI2064VE-100LJ84 |
| 2064VL | 100 BGA | ispLSI2064VL-100LB100 |
| 2064VL | 100 TQFP | ispLSI2064VL-100LT100 |
| 2064VE | 44 PLCC | ispLSI2064VE-100LJ44 |
| 2064VE | 44 TQFP | ispLSI2064VE-100LT44 |
| 2064VL | 44 PLCC | ispLSI2064VL-100LJ44 |
| 2064VL | 44 TQFP | ispLSI2064VL-100LT44 |
| 2096A | 128 PQFP | ispLSI2096A-100LQ128 |
| 2096A | 128 TQFP | ispLSI2096A-100LT128 |
| 2096E | 128 PQFP | ispLSI2096E-100LQ128 |
| 2096E | 128 TQFP | ispLSI2096E-100LT128 |
| 2096VE | 128 PQFP | ispLSI2096VE-100LQ128 |
| 2096VE | 128 TQFP | ispLSI2096VE-100LT128 |
| 2096VL | 128 TQFP | ispLSI2096VL-100LT128 |
| 2128A | 160 PQFP | ispLSI2128A-100LQ160 |
| 2128A | 176 TQFP | ispLSI2128A-100LT176 |
| 2128E | 176 TQFP | ispLSI2128E-100LT176 |
| 2128VE | 160 PQFP | ispLSI2128VE-100LQ160 |
| 2128VE | 176 TQFP | ispLSI2128VE-100LT176 |
| 2128VE | 208 BGA | ispLSI2128VE-100LB208 |
| 2128VL | 160 PQFP | ispLSI2128VL-100LQ160 |
| 2128VL | 176 TQFP | ispLSI2128VL-100LT176 |
| 2128VL | 208 BGA | ispLSI2128VL-100LB208 |
| 2128VE | 100 BGA | ispLSI2128VE-100LB100 |
| 2128VE | 100 TQFP | ispLSI2128VE-100LT100 |
| 2128VL | 100 BGA | ispLSI2128VL-100LB100 |
| 2128VL | 100 TQFP | ispLSI2128VL-100LT100 |
| 2128VE | 84 PLCC | ispLSI2128VE-100LJ84 |
| 2192VE | 128 TQFP | ispLSI2192VE-100LT128 |
| 2192VE | 144 BGA | ispLSI2192VE-100LB144 |
| 2192VL | 128 TQFP | ispLSI2192VL-100LT128 |
| 2192VL | 144 BGA | ispLSI2192VL-100LB144 |

The other speed grades of a listed package are accepted under their own part names.
Other parts are refused by name (`DIE_NOT_IN_SCOPE`, `PACKAGE_NOT_SUPPORTED`).
Pull-up and slew fuses: listed in the report, not decoded.

## Source and build

    src/isplsi.c          the program
    src/tables_1000.h     device tables, 1000 family
    src/tables_2000.h     device tables, 2000 family
    src/selftest_1000.h   the designs embedded for `--selftest`, 1000 family
    src/selftest_2000.h   the designs embedded for `--selftest`, 2000 family
    build.sh              the build

    ./build.sh
    build/isplsidump --selftest

Needs a C99 compiler. C library only. Also builds `isplsidump.exe` (64-bit) when `x86_64-w64-mingw32-gcc` (mingw-w64)
is installed.

## License

GPL-3.0-or-later. Copyright (C) DARKSOFT. See `LICENSE`.

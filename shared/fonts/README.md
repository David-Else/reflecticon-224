# Fonts

The hardware panels' printed lettering (`kit::PanelLayout::legend_face`, `shared/core/panel.hpp`) is drawn
in these faces on every platform. The plugins carry them as binary data (`KitFonts`, `shared/juce/kit.cmake`;
the 224 plugin the Nimbus faces it uses, `224/juce-plugin/CMakeLists.txt`). The web page loads the same files
(`web/build.sh` copies them to `web/page/fonts/`). No system font is asked for, so Windows and Linux show
what the Mac shows.

| face | stands in for | used by (from the photos) |
|---|---|---|
| Geometric: **Jost** Medium, SemiBold, Bold | Futura | the AMS units (RMX16, DMX 15-80): Futura at a Demi weight; the default, so also the V-Verb (no photo of its lettering checked yet) |
| Grotesque: **Nimbus Sans** Regular, Bold | Helvetica | the 224 remotes, SST-282, StarGate, SP2016, DN780, QRS keys, the Ensoniq units, DRE-2000, DVP-1 |
| Extended: **Archivo Expanded** Bold, ExtraBold | Eurostile / Helvetica Extended Bold | H949, the QRS section heads |
| Condensed: **Nimbus Sans Narrow** Bold | Helvetica Narrow Bold | the H949's small labels (the knobs' ends, the function names) |
| **Nimbus Sans** Italic, **Nimbus Roman** Bold Italic | Helvetica Oblique, Times Bold Italic | the 224 plugin only: "Digital Reverb" on the 224X and the 224 |

Each face matches its panels when it is set at the same cap height as the photo: the letter shapes, and the
word's width to within a few per cent (the evidence is local: notes 2026-12-10-0050, `font-audit-2026-12-10/`).

## Files

| File | Source | SHA1 |
|---|---|---|
| `NimbusSans-Regular.ttf` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/fonts/NimbusSans-Regular.ttf | a0f51cf7516679a939a362984f658626749d200a |
| `NimbusSans-Bold.ttf` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/fonts/NimbusSans-Bold.ttf | 33a35e355854c22f4aa7fe07a3bcca21aef1d2be |
| `NimbusSansNarrow-Bold.ttf` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/fonts/NimbusSansNarrow-Bold.ttf | 6980b298ab8f22b09d8dbc4edb641b8da71d0c38 |
| `NimbusSans-Italic.ttf` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/fonts/NimbusSans-Italic.ttf | 5f2a5c3b514d07254c049d92eb0de6e1a377abc2 |
| `NimbusRoman-BoldItalic.ttf` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/fonts/NimbusRoman-BoldItalic.ttf | ad823c0104e2c4bfec5e02ced6e284f3518b067c |
| `COPYING-urw-base35.txt` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/COPYING (the AGPL-3.0 text) | 78e50e186b04c8fe1defaa098f1c192181b3d837 |
| `LICENSE-urw-base35.txt` | https://raw.githubusercontent.com/ArtifexSoftware/urw-base35-fonts/20200910/LICENSE (the licence and its exception) | bfb6d621b392371ea69ff0ea26ec09e12581555b |
| `Jost-Medium.ttf` | instance wght=500 of `Jost[wght].ttf` (below) | 1d386d2db152445a543a601bb3719c239dce067b |
| `Jost-SemiBold.ttf` | instance wght=600 | e341238aef0a67c38a8c4d699142c202b7c60f5a |
| `Jost-Bold.ttf` | instance wght=700 | 2d6f5a40b17af5f6fcd589fbda4a3c49b81f9fa5 |
| `LICENSE-jost-OFL.txt` | https://raw.githubusercontent.com/google/fonts/1179807583d55291a13604e30b6affd988d08bb4/ofl/jost/OFL.txt | 734a612311d9da39879eedaed47b08803e003b99 |
| `ArchivoExpanded-Bold.ttf` | instance wdth=125 wght=700 of `Archivo[wdth,wght].ttf` (below) | 256840cdc37b3692092c58a2079fab2bccb6a989 |
| `ArchivoExpanded-ExtraBold.ttf` | instance wdth=125 wght=800 | 5ba4bfe7d9ddfb547f9bc4b9ce7293c1b3472883 |
| `LICENSE-archivo-OFL.txt` | https://raw.githubusercontent.com/google/fonts/1179807583d55291a13604e30b6affd988d08bb4/ofl/archivo/OFL.txt | 35d54efe9577f2057e8bdb5f77ec50e21fd0c09c |

- **Nimbus Sans**, **Nimbus Sans Narrow**, **Nimbus Roman**: tag `20200910` of github.com/ArtifexSoftware/urw-base35-fonts, unmodified. Copyright 2014
  (URW)++ Design & Development. AGPL-3.0, Reflecticon's own licence, with an exception for embedding the
  fonts in PostScript and PDF documents.
- **Jost**: `ofl/jost/Jost[wght].ttf` at google/fonts commit `1179807583d55291a13604e30b6affd988d08bb4`
  (SHA1 90aca5f3bcd075b2894da532c88b168edcb4ce9d). Copyright 2020 The Jost Project Authors
  (github.com/indestructible-type). SIL Open Font License 1.1.
- **Archivo**: `ofl/archivo/Archivo[wdth,wght].ttf` at the same commit (SHA1
  7b9deb8883fbf04a3a623094affd293bdae5a0fe). Copyright 2020 The Archivo Project Authors
  (github.com/Omnibus-Type/Archivo). SIL Open Font License 1.1.
- The OFL fonts declare no Reserved Font Name. The static cuts are made with fontTools 4.69.1:
  `fonttools varLib.instancer <font> wght=600 -o Jost-SemiBold.ttf --update-name-table`
  (`wdth=125 wght=800` for the Archivo cuts). Nothing else is changed.

`shared/package_licences.sh` puts the `LICENSE*` files here into every release archive, since every plugin
carries the fonts.

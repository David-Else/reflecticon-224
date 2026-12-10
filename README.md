# reflecticon

This started as an emulation of one reverb machine from the service manual schematics: the 1978 Lexicon 224 (and 224x and 224xl).

I've since added fourteen more early reverbs and delay units:
* AMS RMX16
* AMS DMX 15-80s
* Klark Teknik DN780
* Ursa Major StarGate 323
* Quantec QRS
* Ursa Major Space Station SST-282
* Eventide SP2016
* Behringer REV2496 V-Verb
* Sony DRE-2000
* Ensoniq DP/4
* Ensoniq DP/2
* Ensoniq DP/Pro
* Korg DVP-1 (a voice processor)
* Eventide H949 Harmonizer

The Lexicon 224 has a web demo (you still need to supply the ROMs): https://joelanders.github.io/reflecticon/

* Makers and model names are named only to say what is emulated. This project is not affiliated with
or endorsed by any of them or their owners.

The Lexicon 224 is still the most interesting to me.

[Biography of the machine's designer](https://www.davidgriesinger.com/biographies/) (with photo of him prototyping on the bench!).

I'm still not sure what's more impressive: designing the reverb *algorithms* that sound good ~50 years later (presumably initially without realtime rendering hardware) or
designing and building the *machine* that runs the algorithms. 1975-1978 predates DSP chips by a few years, so David Griesinger built a
programmable DSP out of a few boards of 7400 series TTL logic chips. An 8080 host computer writes ~100 32-bit instructions to a shared
Writable Control Store, and these run in a straight line once per audio frame. Throughput is one Delay Memory access and one MAC per instruction.

The web demo:

<img width="750" alt="The web page" src="https://github.com/user-attachments/assets/c0db1bfa-9a64-4a50-8ab3-c72e130a686f" />

The plugin:

<img width="560" alt="The plugin" src="https://github.com/user-attachments/assets/230c2c7c-5f06-43e8-8b63-90de70f8466e" />

The plugin's hardware view (the 224's control head, and the 224XL's LARC):

<img width="280" alt="The 224 control head" src="https://github.com/user-attachments/assets/a58cdeec-49b2-43c3-b6c8-77c14cbbab32" /> <img width="280" alt="The 224XL LARC" src="https://github.com/user-attachments/assets/111c6758-bf81-420f-8674-5af70d3eb166" />

The other machines:

<img width="750" alt="AMS RMX16" src="https://github.com/user-attachments/assets/0e3b7f7c-77da-4af1-a4b8-95a10f656096" />

<img width="750" alt="AMS DMX 15-80s" src="https://github.com/user-attachments/assets/6bcdfb71-bf53-458f-b11c-7f197d64d3c5" />

<img width="750" alt="Klark Teknik DN780" src="https://github.com/user-attachments/assets/23a9f53b-4052-4ea6-8cf2-a0a3f5a3bfde" />

<img width="750" alt="Ursa Major StarGate 323" src="https://github.com/user-attachments/assets/3927fccf-d8ca-4546-b5b1-eb27a39d312d" />

<img width="750" alt="Quantec QRS" src="https://github.com/user-attachments/assets/f16f7984-24f5-48e2-a9a4-863f0cf09108" />

<img width="750" alt="Ursa Major Space Station SST-282" src="https://github.com/user-attachments/assets/9ab14f80-dd69-4a79-9d64-def8f04d4755" />

<img width="750" alt="Eventide SP2016" src="https://github.com/user-attachments/assets/0a522bd1-50e4-4021-b183-ed9b73fab882" />

<img width="750" alt="Behringer REV2496 V-Verb" src="https://github.com/user-attachments/assets/5af11a52-8665-47a3-add7-28842642341f" />

<img width="750" alt="V-Verb, easy controls" src="https://github.com/user-attachments/assets/b861964f-6433-4894-92fc-b4b5433d286c" />

<img width="300" alt="Sony DRE-2000" src="https://github.com/user-attachments/assets/cf82864c-a722-4dd1-8ee6-ee299909c0fe" />

<img width="750" alt="Ensoniq DP/4" src="https://github.com/user-attachments/assets/32c1996a-475d-4964-9a45-8bfc47cc58fe" />

<img width="750" alt="Ensoniq DP/2" src="https://github.com/user-attachments/assets/816f0cef-0064-4b7e-9480-7cdf8b1dc642" />

<img width="750" alt="Ensoniq DP/Pro" src="https://github.com/user-attachments/assets/49e2cf63-4dae-42aa-892c-49535a3b9bcd" />

<img width="750" alt="Korg DVP-1" src="https://github.com/user-attachments/assets/52bfde3f-b065-4392-a9b4-5964aea2a34c" />

<img width="750" alt="Eventide H949 Harmonizer" src="https://github.com/user-attachments/assets/25de8438-46a7-45a1-ad40-d8df8eb80c39" />

## Layout

```
224/
  8080                 I made an 8080 emulator with https://github.com/floooh/chips
  sbc                  The board with the 8080 on it
  emulator             All the boards brought together
  juce-plugin          JUCE plugin
  analog               SPICE simulations of analog parts
  gate-level-verilog   1:1 with the chips on the schematics
  board-level-verilog  Higher abstraction level
  isa-level-verilog    Highest abstraction level
  isa-level-cpp        The fast version
  schematics
  web-demo
rmx16/  dmx1580/  dn780/  sg323/  qrs/  sst282/  sp2016/  vverb/  dre2000/  dp4/  dp2/  dppro/  dvp1/  h949/
  core/         the emulator
  plugin/       the plugin's machine definition and front panel
  tests/        check_machine: the machine against its ROMs
ensoniq/        the ES5510 and 6303 cores dp4/ and dp2/ share
shared/         code the machines above share: the plugin framework (JUCE), ROM recognition,
                threading, the hardware-panel API, host checks
web/            one web page for rmx16, dmx1580, dn780, sg323, qrs, sst282, sp2016, dre2000, dp4, dp2 and h949
```


## Building

The 224: `make help` in `224/` lists the targets. Your ROMs go in `224/firmware/`.

The others, from this folder (JUCE 8 is fetched unless you point at a copy):

```
cmake -S . -B build -G Ninja [-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE]
cmake --build build
build/rmx16/rmx16_check_machine <folder with your RMX16 ROMs>
sh web/build.sh && python3 -m http.server -d web/page 8323
```

See [`shared/README.md`](shared/README.md) and [`web/README.md`](web/README.md).

## License

AGPL-3.0. Third-party code keeps its own licence (see the `LICENSE-*` files beside it).

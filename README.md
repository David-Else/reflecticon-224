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

<img width="280" alt="The 224 control head" src="https://github.com/user-attachments/assets/8cfc7c9c-42fc-4749-a0e3-195e9fbc731c" /> <img width="280" alt="The 224XL LARC" src="https://github.com/user-attachments/assets/d5d79772-287a-414c-ba2f-cb6f7d78176a" />

The other machines:

<img width="750" alt="AMS RMX16" src="https://github.com/user-attachments/assets/c6661f52-9436-4772-92fe-3e8b707bc2e0" />

<img width="750" alt="AMS DMX 15-80s" src="https://github.com/user-attachments/assets/3a3c6a32-ad5c-4016-ae4a-926a5ce5d74a" />

<img width="750" alt="Klark Teknik DN780" src="https://github.com/user-attachments/assets/bcd616ff-0f16-4450-8d6b-1b286000a62f" />

<img width="750" alt="Ursa Major StarGate 323" src="https://github.com/user-attachments/assets/1600f3da-a9ec-4105-abf5-8adb3d576fd3" />

<img width="750" alt="Quantec QRS" src="https://github.com/user-attachments/assets/78262aa4-e010-4d4f-b97d-2f17adf253d6" />

<img width="750" alt="Ursa Major Space Station SST-282" src="https://github.com/user-attachments/assets/61a645a0-a51f-4564-8857-1678d49d465a" />

<img width="750" alt="Eventide SP2016" src="https://github.com/user-attachments/assets/56ef7fc7-c29c-4906-a427-e9ce349447f3" />

<img width="750" alt="Behringer REV2496 V-Verb" src="https://github.com/user-attachments/assets/7c5e5724-a280-475d-baa0-c7f4b861463e" />

<img width="750" alt="V-Verb, easy controls" src="https://github.com/user-attachments/assets/896223ab-911f-4c4d-9d13-1952c6fbb2ba" />

<img width="300" alt="Sony DRE-2000" src="https://github.com/user-attachments/assets/7877b538-801c-4d2c-a630-1690a7410e26" />

<img width="750" alt="Ensoniq DP/4" src="https://github.com/user-attachments/assets/37561a48-33ed-4895-9179-b1feb2fb28a1" />

<img width="750" alt="Ensoniq DP/2" src="https://github.com/user-attachments/assets/64d1dcf6-4ef8-4c35-8f36-16e79e595675" />

<img width="750" alt="Ensoniq DP/Pro" src="https://github.com/user-attachments/assets/aa258ef0-5eb8-4234-bdd1-0768252f5132" />

<img width="750" alt="Korg DVP-1" src="https://github.com/user-attachments/assets/bd3c2820-e464-46fe-aa9a-f637b653fe00" />

<img width="750" alt="Eventide H949 Harmonizer" src="https://github.com/user-attachments/assets/4857bb71-7c51-4954-a0af-750904226b44" />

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

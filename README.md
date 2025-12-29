# SNESRecomp TracerEmu from "LakeSnes"

This emulator is a modified version of [the LakeSnes emulator](https://github.com/angelo-wf/LakeSnes) written in C by [angelo-wf](https://github.com/angelo-wf).

This version produces a trace file used by SNESRecomp, containing every unique memory addresses executed by the CPU, along with metadata captured from the emulator.<br>
Here is an example for Earthbound:
```
0000FFC0
1
0 0 1 C0 C08C1B E8EC0827
0 0 1 C0 C08C1A E8E8EC08
0 0 1 C0 C08C19 FAE8E8EC
0 0 1 C0 C08C15 22D58CC0
0 0 1 C0 C08C14 6822D58C
0 0 1 C0 C08C13 AA6822D5
0 0 1 C0 C08C10 BD4826AA
0 0 1 C0 C08C0F A8BD4826
0 0 1 C0 C08C0C BD8826A8
``` 
The first line is the offset of the ROM header.<br>
The second line is the ROM Mapping (0=LoROM, 1=HiROM, ...)<br>
The following lines are the executed addresses along with metadata (M and X flags bank, ...). There are duplicated lines if the code is runned in RAM.

## Compiling

**/!\\ This currently only works on Windows for now**

This version of the emulator uses the lightweight [KMAK Build System](https://github.com/komodoresoft/KMAK).<br>

### 1. Install SDL2
First, download the latest version of SDL2 here: https://github.com/libsdl-org/SDL/releases/tag/release-2.32.6<br>
Copy the following into the **project root**:

- the `include` folder  
- the `lib` folder  
- the `SDL2.dll` file  

### 2. Build
Then, run this command and you are done:
```
kmak make.kmak build
```

## Running

After compiling the emulator:
- Execute the emulator
- Drag and drop your ROM file
- The emulator will automatically capture addresses as the game is running
- Once the emulator is closed properly (with the `X` button), the emulator will save the trace in a `.txt` with the same name as your ROM.

## Information

For more information, read the original repository's README.md.

The save RAM files and savestates are stored in `%APPDATA%/LakeSnes`

## License

This project is licensed under the MIT license (see LICENSE.txt).

It uses:
- [kuba--/zip](https://github.com/kuba--/zip) (Unlicense)
- [SDL2](https://github.com/libsdl-org/SDL) (zlib license)
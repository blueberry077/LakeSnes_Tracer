
#include <iostream>
#include <set>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include <sys/types.h>
#include <sys/stat.h>
#include "strings.h"

#ifdef SDL2SUBDIR
#include <SDL2/SDL.h>
#else
#include <SDL.h>
#endif

#include "zip.h"

#include "snes.h"
#include "tracing.h"

/* depends on behaviour:
casting uintX_t to/from intX_t does 'expceted' unsigned<->signed conversion
  ((int8_t) 255) == -1
same with assignment
  int8_t a; a = 0xff; a == -1
overflow is handled as expected
  (uint8_t a = 255; a++; a == 0; uint8_t b = 0; b--; b == 255)
clipping is handled as expected
  (uint16_t a = 0x123; uint8_t b = a; b == 0x23)
giving non 0/1 value to boolean makes it 0/1
  (bool a = 2; a == 1)
giving out-of-range vaue to function parameter clips it in range
  (void test(uint8_t a) {...}; test(255 + 1); a == 0 within test)
int is at least 32 bits
shifting into sign bit makes value negative
  int a = ((int16_t) (0x1fff << 3)) >> 3; a == -1
*/

static struct {
  // rendering
  SDL_Window* window;
  SDL_Renderer* renderer;
  SDL_Texture* texture;
  // audio
  SDL_AudioDeviceID audioDevice;
  int audioFrequency;
  int16_t* audioBuffer;
  // paths
  char* prefPath;
  char* pathSeparator;
  // snes, timing
  Snes* snes;
  float wantedFrames;
  int wantedSamples;
  // loaded rom
  bool loaded;
  char* romName;
  char* savePath;
  char* statePath;
} glb = {};

static uint8_t* readFile(const char* name, int* length);
static void loadRom(const char* path);
static void closeRom(void);
static void setPaths(const char* path);
static void setTitle(const char* path);
static bool checkExtention(const char* name, bool forZip);
static void playAudio(void);
static void renderScreen(void);
static void handleInput(int keyCode, bool pressed);

int main(int argc, char** argv) {
  // set up SDL
  if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
    printf("Failed to init SDL: %s\n", SDL_GetError());
    return 1;
  }
  glb.window = SDL_CreateWindow("LakeSnes", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 512, 480, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if(glb.window == NULL) {
    printf("Failed to create window: %s\n", SDL_GetError());
    return 1;
  }
  glb.renderer = SDL_CreateRenderer(glb.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if(glb.renderer == NULL) {
    printf("Failed to create renderer: %s\n", SDL_GetError());
    return 1;
  }
  SDL_RenderSetLogicalSize(glb.renderer, 512, 480); // preserve aspect ratio
  glb.texture = SDL_CreateTexture(glb.renderer, SDL_PIXELFORMAT_RGBX8888, SDL_TEXTUREACCESS_STREAMING, 512, 480);
  if(glb.texture == NULL) {
    printf("Failed to create texture: %s\n", SDL_GetError());
    return 1;
  }
  // get pref path, create directories
  glb.prefPath = SDL_GetPrefPath("", "LakeSnes");
  char* savePath = (char*)malloc(strlen(glb.prefPath) + 6); // "saves" (5) + '\0'
  char* statePath = (char*)malloc(strlen(glb.prefPath) + 7); // "states" (6) + '\0'
  strcpy(savePath, glb.prefPath);
  strcat(savePath, "saves");
  strcpy(statePath, glb.prefPath);
  strcat(statePath, "states");
#ifdef _WIN32
  mkdir(savePath); // ignore mkdir error, this (should) mean that the directory already exists
  mkdir(statePath);
  glb.pathSeparator = "\\";
#else
  mkdir(savePath, S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
  mkdir(statePath, S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
  glb.pathSeparator = "/";
#endif
  free(savePath);
  free(statePath);
  // set up audio
  glb.audioFrequency = 48000;
  SDL_AudioSpec want, have;
  SDL_memset(&want, 0, sizeof(want));
  want.freq = glb.audioFrequency;
  want.format = AUDIO_S16;
  want.channels = 2;
  want.samples = 2048;
  want.callback = NULL; // use queue
  glb.audioDevice = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
  if(glb.audioDevice == 0) {
    printf("Failed to open audio device: %s\n", SDL_GetError());
    return 1;
  }
  glb.audioBuffer = (int16_t*)malloc(glb.audioFrequency / 50 * 4); // *2 for stereo, *2 for sizeof(int16)
  SDL_PauseAudioDevice(glb.audioDevice, 0);
  // print version
  SDL_version version;
  SDL_version compiledVersion;
  SDL_GetVersion(&version);
  SDL_VERSION(&compiledVersion);
  printf(
    "LakeSnes - Running with SDL %d.%d.%d (compiled with %d.%d.%d)\n",
    version.major, version.minor, version.patch, compiledVersion.major, compiledVersion.minor, compiledVersion.patch
  );
  // init snes, load rom
  glb.snes = snes_init();
  glb.wantedFrames = 1.0 / 60.0;
  glb.wantedSamples = glb.audioFrequency / 60;
  glb.loaded = false;
  glb.romName = NULL;
  glb.savePath = NULL;
  glb.statePath = NULL;
  if(argc >= 2) {
    loadRom(argv[1]);
  } else {
    puts("No rom loaded");
  }
  // sdl loop
  bool running = true;
  bool paused = false;
  bool runOne = false;
  bool turbo = false;
  SDL_Event event;
  int fullscreenFlags = 0;
  // timing
  uint64_t countFreq = SDL_GetPerformanceFrequency();
  uint64_t lastCount = SDL_GetPerformanceCounter();
  float timeAdder = 0.0;

  while(running) {
    while(SDL_PollEvent(&event)) {
      switch(event.type) {
        case SDL_KEYDOWN: {
          switch(event.key.keysym.sym) {
            case SDLK_r: snes_reset(glb.snes, false); break;
            case SDLK_e: snes_reset(glb.snes, true); break;
            case SDLK_o: runOne = true; break;
            case SDLK_p: paused = !paused; break;
            case SDLK_t: turbo = true; break;
            case SDLK_j: {
              char* filePath = (char*)malloc(strlen(glb.prefPath) + 9); // "dump.bin" (8) + '\0'
              strcpy(filePath, glb.prefPath);
              strcat(filePath, "dump.bin");
              printf("Dumping to %s...\n", filePath);
              FILE* f = fopen(filePath, "wb");
              if(f == NULL) {
                puts("Failed to open file for writing");
                free(filePath);
                break;
              }
              fwrite(glb.snes->ram, 0x20000, 1, f);
              fwrite(glb.snes->ppu->vram, 0x10000, 1, f);
              fwrite(glb.snes->ppu->cgram, 0x200, 1, f);
              fwrite(glb.snes->ppu->oam, 0x200, 1, f);
              fwrite(glb.snes->ppu->highOam, 0x20, 1, f);
              fwrite(glb.snes->apu->ram, 0x10000, 1, f);
              fclose(f);
              free(filePath);
              break;
            }
            case SDLK_l: {
              // run one cpu cycle
              snes_runCpuCycle(glb.snes);
              char line[80];
              getProcessorStateCpu(glb.snes, line);
              puts(line);
              break;
            }
            case SDLK_k: {
              // run one spc cycle
              snes_runSpcCycle(glb.snes);
              char line[57];
              getProcessorStateSpc(glb.snes, line);
              puts(line);
              break;
            }
            case SDLK_m: {
              // save state
              int size = snes_saveState(glb.snes, NULL);
              uint8_t* stateData = (uint8_t*)malloc(size);
              snes_saveState(glb.snes, stateData);
              FILE* f = fopen(glb.statePath, "wb");
              if(f != NULL) {
                fwrite(stateData, size, 1, f);
                fclose(f);
                puts("Saved state");
              } else {
                puts("Failed to save state");
              }
              free(stateData);
              break;
            }
            case SDLK_n: {
              // load state
              int size = 0;
              uint8_t* stateData = readFile(glb.statePath, &size);
              if(stateData != NULL) {
                if(snes_loadState(glb.snes, stateData, size)) {
                  puts("Loaded state");
                } else {
                  puts("Failed to load state, file contents invalid");
                }
                free(stateData);
              } else {
                puts("Failed to load state, failed to read file");
              }
              break;
            }
            case SDLK_RETURN: {
              if(event.key.keysym.mod & KMOD_ALT) {
                fullscreenFlags ^= SDL_WINDOW_FULLSCREEN_DESKTOP;
                SDL_SetWindowFullscreen(glb.window, fullscreenFlags);
              }
              break;
            }
          }
          if((event.key.keysym.mod & (KMOD_ALT | KMOD_CTRL | KMOD_GUI)) == 0) {
            // only send keypress if not holding ctrl/alt/meta
            handleInput(event.key.keysym.sym, true);
          }
          break;
        }
        case SDL_KEYUP: {
          switch(event.key.keysym.sym) {
            case SDLK_t: turbo = false; break;
          }
          handleInput(event.key.keysym.sym, false);
          break;
        }
        case SDL_QUIT: {
          running = false;
          break;
        }
        case SDL_DROPFILE: {
          char* droppedFile = event.drop.file;
          loadRom(droppedFile);
          SDL_free(droppedFile);
          break;
        }
      }
    }

    uint64_t curCount = SDL_GetPerformanceCounter();
    uint64_t delta = curCount - lastCount;
    lastCount = curCount;
    float seconds = delta / (float) countFreq;
    timeAdder += seconds;
    // allow 2 ms earlier, to prevent skipping due to being just below wanted
    while(timeAdder >= glb.wantedFrames - 0.002) {
      timeAdder -= glb.wantedFrames;
      // run frame
      if(glb.loaded && (!paused || runOne)) {
        runOne = false;
        if(turbo) {
          snes_runFrame(glb.snes);
        }
        snes_runFrame(glb.snes);
        playAudio();
        renderScreen();
      }
    }

    SDL_RenderClear(glb.renderer);
    SDL_RenderCopy(glb.renderer, glb.texture, NULL, NULL);
    SDL_RenderPresent(glb.renderer); // should vsync
  }
  // close rom (saves battery)
  closeRom();
  // free snes
  snes_free(glb.snes);
  // clean sdl and free global allocs
  SDL_PauseAudioDevice(glb.audioDevice, 1);
  SDL_CloseAudioDevice(glb.audioDevice);
  free(glb.audioBuffer);
  SDL_free(glb.prefPath);
  if(glb.romName) free(glb.romName);
  if(glb.savePath) free(glb.savePath);
  if(glb.statePath) free(glb.statePath);
  SDL_DestroyTexture(glb.texture);
  SDL_DestroyRenderer(glb.renderer);
  SDL_DestroyWindow(glb.window);
  SDL_Quit();
  return 0;
}

static void playAudio() {
  snes_setSamples(glb.snes, glb.audioBuffer, glb.wantedSamples);
  if(SDL_GetQueuedAudioSize(glb.audioDevice) <= glb.wantedSamples * 4 * 6) {
    // don't queue audio if buffer is still filled
    SDL_QueueAudio(glb.audioDevice, glb.audioBuffer, glb.wantedSamples * 4);
  }
}

static void renderScreen() {
  void* pixels = NULL;
  int pitch = 0;
  if(SDL_LockTexture(glb.texture, NULL, &pixels, &pitch) != 0) {
    printf("Failed to lock texture: %s\n", SDL_GetError());
    return;
  }
  snes_setPixels(glb.snes, (uint8_t*) pixels);
  SDL_UnlockTexture(glb.texture);
}

static void handleInput(int keyCode, bool pressed) {
  switch(keyCode) {
    case SDLK_z: snes_setButtonState(glb.snes, 1, 0, pressed); break;
    case SDLK_a: snes_setButtonState(glb.snes, 1, 1, pressed); break;
    case SDLK_RSHIFT: snes_setButtonState(glb.snes, 1, 2, pressed); break;
    case SDLK_RETURN: snes_setButtonState(glb.snes, 1, 3, pressed); break;
    case SDLK_UP: snes_setButtonState(glb.snes, 1, 4, pressed); break;
    case SDLK_DOWN: snes_setButtonState(glb.snes, 1, 5, pressed); break;
    case SDLK_LEFT: snes_setButtonState(glb.snes, 1, 6, pressed); break;
    case SDLK_RIGHT: snes_setButtonState(glb.snes, 1, 7, pressed); break;
    case SDLK_x: snes_setButtonState(glb.snes, 1, 8, pressed); break;
    case SDLK_s: snes_setButtonState(glb.snes, 1, 9, pressed); break;
    case SDLK_d: snes_setButtonState(glb.snes, 1, 10, pressed); break;
    case SDLK_c: snes_setButtonState(glb.snes, 1, 11, pressed); break;
  }
}

static bool checkExtention(const char* name, bool forZip) {
  if(name == NULL) return false;
  int length = strlen(name);
  if(length < 4) return false;
  if(forZip) {
    if(strcasecmp(name + length - 4, ".zip") == 0) return true;
  } else {
    if(strcasecmp(name + length - 4, ".smc") == 0) return true;
    if(strcasecmp(name + length - 4, ".sfc") == 0) return true;
  }
  return false;
}

static void loadRom(const char* path) {
  // zip library from https://github.com/kuba--/zip
  int length = 0;
  uint8_t* file = NULL;
  if(checkExtention(path, true)) {
    struct zip_t* zip = zip_open(path, 0, 'r');
    if(zip != NULL) {
      int entries = zip_total_entries(zip);
      for(int i = 0; i < entries; i++) {
        zip_entry_openbyindex(zip, i);
        const char* zipFilename = zip_entry_name(zip);
        if(checkExtention(zipFilename, false)) {
          printf("Read \"%s\" from zip\n", zipFilename);
          size_t size = 0;
          zip_entry_read(zip, (void**) &file, &size);
          length = (int) size;
          break;
        }
        zip_entry_close(zip);
      }
      zip_close(zip);
    }
  } else {
    file = readFile(path, &length);
  }
  if(file == NULL) {
    printf("Failed to read file '%s'\n", path);
    return;
  }
  // close currently loaded rom (saves battery)
  closeRom();
  // load new rom
  if(snes_loadRom(glb.snes, file, length)) {
    // get rom name and paths, set title
    setPaths(path);
    setTitle(glb.romName);
    // set wantedFrames and wantedSamples
    glb.wantedFrames = 1.0 / (glb.snes->palTiming ? 50.0 : 60.0);
    glb.wantedSamples = glb.audioFrequency / (glb.snes->palTiming ? 50 : 60);
    glb.loaded = true;
    // load battery for loaded rom
    int size = 0;
    uint8_t* saveData = readFile(glb.savePath, &size);
    if(saveData != NULL) {
      if(snes_loadBattery(glb.snes, saveData, size)) {
        printf("Loaded battery data: %s\n", glb.savePath);
      } else {
        puts("Failed to load battery data");
      }
      free(saveData);
    }
    
    switch(glb.snes->mapmode) {
      case 0: glb.snes->cpu->map = pc_to_LoRom; break;
      case 1: glb.snes->cpu->map = pc_to_HiRom; break;
      default:
        glb.snes->cpu->map = pc_to_dummy;
    }
  } // else, rom load failed, old rom still loaded
  free(file);
  
  if (!glb.snes->cpu->code.empty()) {
    glb.snes->cpu->code.clear();
  }
  if (!glb.snes->cpu->addrlist.empty()) {
    glb.snes->cpu->addrlist.clear();
  }
  if (!glb.snes->cpu->WRAM_code.empty()) {
    glb.snes->cpu->WRAM_code.clear();
  }
}

void visite_more_addresses(void) {
  // We can't explore more for WRAM addresses because the code might be
  // unloaded and it is a bad idea.
  while (!glb.snes->cpu->addrlist.empty()) {
    auto it_entry = glb.snes->cpu->addrlist.begin();
    const CodeBlock cb0 = it_entry->second;
    
    // init code
    CodeBlock cb;
    cb.pc = glb.snes->cpu->map(cb0.pc);
    cb.m = cb0.m;
    cb.x = cb0.x;
    cb.k = cb0.k;
    cb.type = 1;
    
    int brk_timer = 0; // checking for data (not really practically but should work)
    glb.snes->cpu->addrlist.erase(glb.snes->cpu->addrlist.begin());
    while (1) {
      int exit_loop = 0;
      uint8_t a = cpu_read(glb.snes->cpu, cb.pc + 0);
      uint8_t b = cpu_read(glb.snes->cpu, cb.pc + 1);
      uint8_t c = cpu_read(glb.snes->cpu, cb.pc + 2);
      uint8_t d = cpu_read(glb.snes->cpu, cb.pc + 3);
      cb.ins = (a << 24) | (b << 16) | (c << 8) | d;
      
      auto it = glb.snes->cpu->code.find(cb.pc);
      if (it != glb.snes->cpu->code.end()) {
        break;
      }
      glb.snes->cpu->code[cb.pc] = cb;
      cb.type = 1;
      
      switch (a) {
        // one byte ins
        case 0x08: // php
        case 0x0B: // phd
        case 0x0A: // asl a 
        case 0x18: // clc
        case 0x1A: // inc a
        case 0x1B: // tcs
        case 0x28: // plp
        case 0x38: // sec
        case 0x2B: // pld
        case 0x2A: // rol a
        case 0x3B: // tsc
        case 0x3A: // dec a
        case 0x4B: // phk
        case 0x58: // cli
        case 0x5A: // phy
        case 0x5B: // tcd
        case 0x48: // pha
        case 0x4A: // lsr a
        case 0x8A: // txa
        case 0x8B: // phb
        case 0x88: // dey
        case 0x6A: // ror a
        case 0x7A: // ply
        case 0x7B: // tdc
        case 0x78: // sei
        case 0x68: // pla
        case 0x9A: // txs
        case 0x9B: // txy
        case 0x98: // tya
        case 0xAA: // tax
        case 0xAB: // plb
        case 0xA8: // tay
        case 0xCA: // dex
        case 0xCB: // wai
        case 0xBA: // tsx
        case 0xBB: // tyx
        case 0xC8: // iny
        case 0xB8: // clv
        case 0xD8: // cld
        case 0xDA: // phx
        case 0xDB: // stp
        case 0xE8: // inx
        case 0xEA: // nop
        case 0xEB: // xba
        case 0xF8: // sed
        case 0xFA: // plx
        case 0xFB: // xce
          cb.pc++;
          break;
        
        case 0x60: // rts
        case 0x6B: // rtl
        case 0x40: // rti
          cb.pc++;
          exit_loop = 1;
          break;
        
        // two bytes ins
        case 0x00: // brk #imm
        case 0x02: // cop #imm
          if (brk_timer) {
            exit_loop = 1;
          }
          brk_timer = 3; // safe?
        case 0x42: // wdm #imm
        case 0x01: // ora (dp,X)
        case 0x24: // bit dp
        case 0x25: // and dp
        case 0x26: // rol dp
        case 0x04: // tsb dp
        case 0x05: // ora dp
        case 0x06: // asl dp
        case 0x14: // trb dp
        case 0x34: // bit dp,X
        case 0x35: // and dp,X
        case 0x36: // rol dp,X
        case 0x15: // ora dp,X
        case 0x16: // asl dp,X
        case 0x17: // ora [dp],Y
        case 0x11: // ora (dp),Y
        case 0x12: // ora (dp)
        case 0x07: // ora [dp]
        case 0x03: // ora sr,S
        case 0x13: // ora (sr,S)
        case 0x31: // and (dp),Y
        case 0x32: // and (dp)
        case 0x33: // and (sr,S),Y
        case 0x37: // and [dp],Y
        case 0x23: // and sr,S
        case 0x27: // and [dp]
        case 0x21: // and (dp,X)
        case 0x45: // eor dp
        case 0x46: // lsr dp
        case 0x47: // eor [dp]
        case 0x41: // eor (dp,X)
        case 0x43: // eor sr,S
        case 0x61: // adc (dp,X)
        case 0x63: // adc sr,S
        case 0x64: // stz dp
        case 0x65: // adc dp
        case 0x66: // ror dp
        case 0x67: // adc [dp]
        case 0x51: // eor (dp),Y
        case 0x52: // eor (dp)
        case 0x53: // eor (sr,S),Y
        case 0x55: // eor dp,X
        case 0x56: // lsr dp,X
        case 0x57: // eor [dp],Y
        case 0x81: // sta (dp,X)
        case 0x83: // sta sr,S
        case 0x84: // sty dp
        case 0x85: // sta dp
        case 0x86: // stx dp
        case 0x87: // sta [dp]
        case 0x71: // adc (dp),Y
        case 0x72: // adc (dp)
        case 0x73: // adc (sr,S),Y
        case 0x74: // stz dp,X
        case 0x75: // adc dp,X
        case 0x76: // ror dp,X
        case 0x77: // adc [dp],Y
        case 0x91: // sta (dp),Y
        case 0x92: // sta (dp)
        case 0x93: // sta (sr,S),Y
        case 0x94: // sty dp,X
        case 0x95: // sta dp,X
        case 0x96: // stx dp,Y
        case 0x97: // sta [dp],Y
        case 0xA3: // lda sr,S
        case 0xA4: // ldy dp
        case 0xA5: // lda dp
        case 0xA6: // ldx dp
        case 0xA7: // lda [dp]
        case 0xA1: // lda (dp,X)
        case 0xB1: // lda (dp),Y
        case 0xB2: // lda (dp)
        case 0xB3: // lda (sr,S),Y
        case 0xB4: // ldy dp,X
        case 0xB5: // lda dp,X
        case 0xB6: // ldx dp,Y
        case 0xB7: // lda [dp],Y
        case 0xC3: // cmp sr,S
        case 0xC4: // cpy dp
        case 0xC5: // cmp dp
        case 0xC6: // dec dp
        case 0xC7: // cmp [dp]
        case 0xC1: // cmp (dp,X)
        case 0xD1: // cmp (dp),Y
        case 0xD2: // cmp (dp)
        case 0xD3: // cmp (sr,S),Y
        case 0xD4: // pei (dp)
        case 0xD5: // cmp dp,X
        case 0xD6: // dec dp,X
        case 0xD7: // cmp [dp],Y
        case 0xE1: // sbc (dp,X)
        case 0xE3: // sbc sr,S
        case 0xE4: // cpx dp
        case 0xE5: // sbc dp
        case 0xE6: // inc dp
        case 0xE7: // sbc [dp]
        case 0xF1: // sbc (dp),Y
        case 0xF2: // sbc (dp)
        case 0xF3: // sbc (sr,S),Y
        case 0xF4: // sbc dp,X
        case 0xF5: // sbc dp,X
        case 0xF6: // inc dp,X
        case 0xF7: // sbc [dp],Y
          cb.pc += 2;
          break;
        
        // three bytes ins
        case 0x62: // per rel
        case 0x0C: // tsb addr
        case 0x0D: // ora addr
        case 0x0E: // asl addr
        case 0x8C: // sty addr
        case 0x8D: // sta addr
        case 0x8E: // stx addr
        case 0x19: // ora addr,Y
        case 0x1C: // teb addr
        case 0x1D: // ora addr,X
        case 0x1E: // asl addr,X
        case 0x2C: // bit addr
        case 0x2D: // and addr
        case 0x2E: // rol addr
        case 0x39: // and addr,Y
        case 0x3C: // bit addr,X
        case 0x3D: // and addr,X
        case 0x3E: // rol addr,X
        case 0x4D: // eor addr
        case 0x4E: // lsr addr
        case 0x5D: // eor addr,X
        case 0x5E: // lsr addr,X
        case 0x59: // eor addr,Y
        case 0x44: // mvp src,dst
        case 0x54: // mvn src,dest
        case 0x6D: // adc addr
        case 0x6E: // ror addr
        case 0x79: // adc addr,Y
        case 0x7D: // adc addr,X
        case 0x7E: // ror addr,X
        case 0x99: // sta addr,Y
        case 0x9C: // stz addr
        case 0x9D: // sta addr,X
        case 0x9E: // stz addr,X
        case 0xAC: // ldy addr
        case 0xAD: // lda addr
        case 0xAE: // ldx addr
        case 0xB9: // lda addr,X
        case 0xBC: // ldy addr,X
        case 0xBD: // lda addr,X
        case 0xBE: // ldx addr,Y
        case 0xCC: // cpy addr
        case 0xCD: // com addr
        case 0xCE: // dec addr
        case 0xD9: // cmp addr,Y
        case 0xDD: // cmp addr,X
        case 0xDE: // dec addr,X
        case 0xEC: // cpx addr
        case 0xED: // sbc addr
        case 0xEE: // inc addr
        case 0xF9: // sbc addr,Y
        case 0xFC: // jsr (addr,X)
        case 0xFD: // sbc addr,X
        case 0xFE: // inc addr,X
          cb.pc += 3;
          break;
        
        case 0xDC: // jml [addr]
        case 0x7C: // jmp (addr,X)
        case 0x6C: // jmp (addr)
          cb.pc += 3;
          exit_loop = 1;
          break;
        
        // four bytes ins
        case 0x0F: // ora long
        case 0x1F: // ora long,X
        case 0x2F: // and long
        case 0x3F: // and long,X
        case 0x4F: // eor long
        case 0x5F: // eor long,X
        case 0x6F: // adc long
        case 0x7F: // adc long,X
        case 0x8F: // sta long
        case 0x9F: // sta long,X
        case 0xBF: // lda long,X
        case 0xAF: // lda long
        case 0xCF: // cmp long
        case 0xDF: // cmp long,X
        case 0xEF: // sbc long
        case 0xFF: // sbc long,X
          cb.pc += 4;
          break;
        
        // branches
        
        case 0x80: // bra rel
          exit_loop = 1;
        case 0xF0: // beq rel
        case 0x10: // bpl rel
        case 0x30: // bmi rel
        case 0xD0: // bne rel
        case 0x90: // bcc rel
        case 0xB0: // bcs rel
        case 0x50: // bvc rel
        case 0x70: { // bvs rel
          cb.pc += 2;
          uint32_t abs = cb.pc + (int8_t)b;
          auto it = glb.snes->cpu->code.find(abs);
          if (it == glb.snes->cpu->code.end()) {
            // add to addrlist
            auto it0 = glb.snes->cpu->addrlist.find(abs);
            if (it == glb.snes->cpu->addrlist.end()) {
              CodeBlock next = cb;
              next.pc = abs;
              glb.snes->cpu->addrlist[abs] = next;
            }
          }
          break;
        }
        
        // jump addr
        case 0x4C: // jmp addr
          exit_loop = 1;
        case 0x20: { // jsr addr
          if (exit_loop == 0) {
            cb.type = 1;
          }
          cb.pc += 3;
          uint32_t addr = (cb.k << 16) | (c << 8) | b;
          addr = glb.snes->cpu->map(addr);
          auto it = glb.snes->cpu->code.find(addr);
          if (it == glb.snes->cpu->code.end()) {
            // add to addrlist
            auto it0 = glb.snes->cpu->addrlist.find(addr);
            if (it == glb.snes->cpu->addrlist.end()) {
              CodeBlock next = cb;
              next.pc = addr;
              next.k = cb.k;
              glb.snes->cpu->addrlist[addr] = next;
            }
          }
          break;
        }
          
        // jmp long
        case 0x5C: // jml long
          exit_loop = 1;
        case 0x22: { // jsl long
          if (exit_loop == 0) {
            cb.type = 1;
          }
          cb.pc += 4;
          uint32_t addr = glb.snes->cpu->map((d << 16) | (c << 8) | b);
          auto it = glb.snes->cpu->code.find(addr);
          if (it == glb.snes->cpu->code.end()) {
            // add to addrlist
            auto it0 = glb.snes->cpu->addrlist.find(addr);
            if (it == glb.snes->cpu->addrlist.end()) {
              CodeBlock next = cb;
              next.pc = addr;
              next.k = d;
              glb.snes->cpu->addrlist[addr] = next;
            }
          }
          break;
        }
        
        // two/three bytes bytes variable length
        case 0x69: // adc #imm
        case 0x89: // bit #imm
        case 0xA9: // lda #imm
        case 0x49: // eor #imm
        case 0x29: // and #imm
        case 0x09: // ora #imm
        case 0xC9: // cmp #imm
        case 0xE9: // sbc #imm
          if (cb.m) {
            cb.pc += 2;
          } else {
            cb.pc += 3;
          }
          break;
        
        case 0xA0: // ldy #imm
        case 0xA2: // ldx #imm
        case 0xE0: // cpx #imm
        case 0xC0: // cpy #imm
          if (cb.x) {
            cb.pc += 2;
          } else {
            cb.pc += 3;
          }
          break;
        
        case 0xC2: { // rep #imm
          if (b & 0b00100000) { cb.m = 0; }
          if (b & 0b00010000) { cb.x = 0; }
          cb.pc += 2;
          break;
        }
        
        case 0xE2: { // sep #imm
          if (b & 0b00100000) { cb.m = 1; }
          if (b & 0b00010000) { cb.x = 1; }
          cb.pc += 2;
          break;
        }
      }
      
      if (exit_loop) {
        break;
      }
      
      if (brk_timer)
        brk_timer--;
    }
  }
}

static void closeRom() {
  if(!glb.loaded) return;
  int size = snes_saveBattery(glb.snes, NULL);
  if(size > 0) {
    uint8_t* saveData = (uint8_t*)malloc(size);
    snes_saveBattery(glb.snes, saveData);
    FILE* f = fopen(glb.savePath, "wb");
    if(f != NULL) {
      fwrite(saveData, size, 1, f);
      fclose(f);
      puts("Saved battery data");
    } else {
      puts("Failed to save battery data");
    }
    free(saveData);
  }
  
  visite_more_addresses();
  
  // last check for labels
  for (auto &entry : glb.snes->cpu->code) {
    const CodeBlock &cb = entry.second;
    int op = (cb.ins >> 24);
    switch (op) {
      case 0x80: // bra rel
      case 0xF0: // beq rel
      case 0x10: // bpl rel
      case 0x30: // bmi rel
      case 0xD0: // bne rel
      case 0x90: // bcc rel
      case 0xB0: // bcs rel
      case 0x50: // bvc rel
      case 0x70: { // bvs rel
        int8_t rel = (cb.ins >> 16) & 0xFF;
        uint32_t abs = cb.pc + rel + 2;
        auto it = glb.snes->cpu->code.find(abs);
        if (it != glb.snes->cpu->code.end()) {
          glb.snes->cpu->code[abs].type = 1;
        }
        break;
      }
      default:
        break;
    }
  }
  
  char filename[128];
  sprintf(filename, "%s.txt", glb.romName);
  FILE *f = fopen(filename, "w");
  if (!f) {
    printf("Couldn't open %s for tracing\n", filename);
    return;
  }
  fprintf(f, "%08X\n", glb.snes->headerpos);
  fprintf(f, "%d\n", glb.snes->mapmode);
  for (auto &entry : glb.snes->cpu->code) {
    const CodeBlock &cb = entry.second;
    fprintf(f, "%d %d %d %02X %06X %08X\n", cb.m, cb.x, cb.type, cb.k, cb.pc, cb.ins);
  }
  // WRAM addresses
  for (auto &entry : glb.snes->cpu->WRAM_code) {
    const CodeBlock cb = entry;
    fprintf(f, "%d %d %d %02X %06X %08X\n", cb.m, cb.x, cb.type, cb.k, cb.pc, cb.ins);
  }
  fclose(f);
}

static void setPaths(const char* path) {
  // get rom name
  if(glb.romName) free(glb.romName);
  const char* filename = strrchr(path, glb.pathSeparator[0]); // get last occurence of '/' or '\'
  if(filename == NULL) {
    filename = path;
  } else {
    filename += 1; // skip past '/' or '\' itself
  }
  glb.romName = (char*)malloc(strlen(filename) + 1); // +1 for '\0'
  strcpy(glb.romName, filename);
  // get extension length
  const char* extStart = strrchr(glb.romName, '.'); // last occurence of '.'
  int extLen = extStart == NULL ? 0 : strlen(extStart);
  // get save name
  if(glb.savePath) free(glb.savePath);
  glb.savePath = (char*)malloc(strlen(glb.prefPath) + strlen(glb.romName) + 11); // "saves/" (6) + ".srm" (4) + '\0'
  strcpy(glb.savePath, glb.prefPath);
  strcat(glb.savePath, "saves");
  strcat(glb.savePath, glb.pathSeparator);
  strncat(glb.savePath, glb.romName, strlen(glb.romName) - extLen); // cut off extension
  strcat(glb.savePath, ".srm");
  // get state name
  if(glb.statePath) free(glb.statePath);
  glb.statePath = (char*)malloc(strlen(glb.prefPath) + strlen(glb.romName) + 12); // "states/" (7) + ".lss" (4) + '\0'
  strcpy(glb.statePath, glb.prefPath);
  strcat(glb.statePath, "states");
  strcat(glb.statePath, glb.pathSeparator);
  strncat(glb.statePath, glb.romName, strlen(glb.romName) - extLen); // cut off extension
  strcat(glb.statePath, ".lss");
}

static void setTitle(const char* romName) {
  if(romName == NULL) {
    SDL_SetWindowTitle(glb.window, "LakeSnes");
    return;
  }
  char* title = (char*)malloc(strlen(romName) + 12); // "LakeSnes - " (11) + '\0'
  strcpy(title, "LakeSnes - ");
  strcat(title, romName);
  SDL_SetWindowTitle(glb.window, title);
  free(title);
}

static uint8_t* readFile(const char* name, int* length) {
  FILE* f = fopen(name, "rb");
  if(f == NULL) return NULL;
  fseek(f, 0, SEEK_END);
  int size = ftell(f);
  rewind(f);
  uint8_t* buffer = (uint8_t*)malloc(size);
  if(fread(buffer, size, 1, f) != 1) {
    fclose(f);
    return NULL;
  }
  fclose(f);
  *length = size;
  return buffer;
}

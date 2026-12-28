#pragma once
// What is left of the memory for code, which is of no use for anything else. Single bytes are slow there, words are not, so
// it takes only what moves data. flash_constants.py says where it is, and stops the build when the code needs the room.
struct CodeMemory {
  alignas(4) char buffer[4096];  // the one for whatever moves data: only one request is served at a time
  alignas(4) unsigned char sector[512];  // of the SD card, until it is complete
};
static_assert(sizeof(CodeMemory) == 4608);
extern "C" CodeMemory codeMemory;

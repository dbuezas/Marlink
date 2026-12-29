# Leaves Marlink's texts and constants in the flash: the Arduino core copies them all to RAM, of which there is little.
# Reading single bytes from the flash needs the core's NON32XFER_HANDLER, which is slow, so nothing that runs for every
# byte of an upload may read a constant.
Import("env")

IN_FLASH = "*esp8266/*.cpp.o *esp8266/*/*.cpp.o *core/*.cpp.o *libESP8266SdFat.a:upcase.cpp.o *libESP8266mDNS.a: *libstdc++.a:"


def patch(target, source, env):
    path = str(target[0])
    with open(path) as file:
        script = file.read()
    start = script.index(".irom0.text : ALIGN(4)")
    after = script.index("*(.ver_number)", start)
    lines = "".join(f"{name}(.rodata .rodata.*)\n    " for name in IN_FLASH.split())
    with open(path, "w") as file:
        file.write(script[:after] + lines + ". = ALIGN(4);\n    " + script[after:])
        file.write("\ncodeMemory = 0x40106E00;\n")
        file.write('ASSERT(_text_end <= codeMemory, "The code in RAM needs the room of code_memory.hpp")\n')


env.AddPostAction("$BUILD_DIR/ld/local.eagle.app.v6.common.ld", patch)

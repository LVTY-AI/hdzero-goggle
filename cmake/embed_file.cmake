# Embed a file as a C byte array.
# Usage: cmake -DIN=<file> -DOUT=<file.c> -DNAME=<symbol> -P embed_file.cmake
# Defines: const unsigned char NAME[]; const unsigned int NAME_len;
if(NOT IN OR NOT OUT OR NOT NAME)
	message(FATAL_ERROR "embed_file.cmake: IN, OUT and NAME are required")
endif()

file(READ "${IN}" hex HEX)
string(LENGTH "${hex}" hex_len)
math(EXPR len "${hex_len} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")

file(WRITE "${OUT}"
	"/* Generated from ${IN} by embed_file.cmake -- do not edit. */\n"
	"const unsigned char ${NAME}[] = {\n${bytes}0x00\n};\n"
	"const unsigned int ${NAME}_len = ${len};\n")

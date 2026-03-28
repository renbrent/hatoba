#ifndef ELF64_H
#define ELF64_H

#include <stdint.h>

/*
 * Write a minimal ELF64 static executable.
 *
 * text/text_len — .text segment (machine code)
 * data/data_len — .data segment (strings, constants)
 * entry_offset  — byte offset within .text of the entry point (_start)
 *
 * The file is made executable (chmod +x).
 */
void elf64_write(const char *path,
                 const uint8_t *text, int text_len,
                 const uint8_t *data, int data_len,
                 int entry_offset);

/* Virtual addresses used for the segments */
#define ELF_TEXT_VADDR  0x400000
#define ELF_DATA_VADDR  0x600000

/* Header sizes */
#define ELF_EHDR_SIZE   64
#define ELF_PHDR_SIZE   56
#define ELF_PHDR_COUNT  2
#define ELF_HEADERS_SIZE (ELF_EHDR_SIZE + ELF_PHDR_SIZE * ELF_PHDR_COUNT)

#endif

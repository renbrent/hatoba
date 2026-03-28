#include "elf64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/*  ELF64 structures (matching the spec exactly)                       */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

/* ------------------------------------------------------------------ */
/*  ELF64 writer                                                       */
/* ------------------------------------------------------------------ */

void elf64_write(const char *path,
                 const uint8_t *text, int text_len,
                 const uint8_t *data, int data_len,
                 int entry_offset) {

    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "error: cannot open output file: %s\n", path);
        exit(1);
    }

    /*
     * Layout:
     *   0x0000  ELF header         (64 bytes)
     *   0x0040  Program header 1   (56 bytes) — .text
     *   0x0078  Program header 2   (56 bytes) — .data
     *   0x00B0  .text segment      (text_len bytes)
     *   ...     padding to page boundary
     *   PAGE    .data segment      (data_len bytes)
     *
     * The .data segment must start at a page-aligned file offset
     * to satisfy the ELF constraint: (p_vaddr % p_align) == (p_offset % p_align).
     */

    int text_offset = ELF_HEADERS_SIZE;
    int data_offset = (text_offset + text_len + 0xFFF) & ~0xFFF;
    int padding = data_offset - (text_offset + text_len);

    uint64_t text_vaddr = ELF_TEXT_VADDR + text_offset;
    uint64_t data_vaddr = ELF_DATA_VADDR;

    /* --- ELF header --- */
    Elf64_Ehdr ehdr;
    memset(&ehdr, 0, sizeof(ehdr));

    ehdr.e_ident[0] = 0x7F;
    ehdr.e_ident[1] = 'E';
    ehdr.e_ident[2] = 'L';
    ehdr.e_ident[3] = 'F';
    ehdr.e_ident[4] = 2;       /* ELFCLASS64 */
    ehdr.e_ident[5] = 1;       /* ELFDATA2LSB (little-endian) */
    ehdr.e_ident[6] = 1;       /* EV_CURRENT */
    ehdr.e_ident[7] = 0;       /* ELFOSABI_NONE */

    ehdr.e_type      = 2;      /* ET_EXEC */
    ehdr.e_machine   = 62;     /* EM_X86_64 */
    ehdr.e_version   = 1;
    ehdr.e_entry     = text_vaddr + entry_offset;
    ehdr.e_phoff     = ELF_EHDR_SIZE;
    ehdr.e_shoff     = 0;      /* no section headers */
    ehdr.e_flags     = 0;
    ehdr.e_ehsize    = ELF_EHDR_SIZE;
    ehdr.e_phentsize = ELF_PHDR_SIZE;
    ehdr.e_phnum     = ELF_PHDR_COUNT;
    ehdr.e_shentsize = 0;
    ehdr.e_shnum     = 0;
    ehdr.e_shstrndx  = 0;

    /* --- Program header 1: .text (R+X) --- */
    Elf64_Phdr ph_text;
    memset(&ph_text, 0, sizeof(ph_text));
    ph_text.p_type   = 1;      /* PT_LOAD */
    ph_text.p_flags  = 5;      /* PF_R | PF_X */
    ph_text.p_offset = 0;      /* include headers in the load */
    ph_text.p_vaddr  = ELF_TEXT_VADDR;
    ph_text.p_paddr  = ELF_TEXT_VADDR;
    ph_text.p_filesz = data_offset;  /* headers + code + padding */
    ph_text.p_memsz  = data_offset;
    ph_text.p_align  = 0x1000;

    /* --- Program header 2: .data (R+W) --- */
    Elf64_Phdr ph_data;
    memset(&ph_data, 0, sizeof(ph_data));
    ph_data.p_type   = 1;      /* PT_LOAD */
    ph_data.p_flags  = 6;      /* PF_R | PF_W */
    ph_data.p_offset = data_offset;
    ph_data.p_vaddr  = data_vaddr;
    ph_data.p_paddr  = data_vaddr;
    ph_data.p_filesz = data_len;
    ph_data.p_memsz  = data_len;
    ph_data.p_align  = 0x1000;

    /* --- Write everything --- */
    fwrite(&ehdr, 1, sizeof(ehdr), f);
    fwrite(&ph_text, 1, sizeof(ph_text), f);
    fwrite(&ph_data, 1, sizeof(ph_data), f);
    fwrite(text, 1, text_len, f);

    /* Pad to page boundary so .data satisfies alignment constraint */
    if (padding > 0) {
        uint8_t *zeros = calloc(1, padding);
        fwrite(zeros, 1, padding, f);
        free(zeros);
    }

    if (data_len > 0)
        fwrite(data, 1, data_len, f);

    fclose(f);

    /* Make executable */
    chmod(path, 0755);
}

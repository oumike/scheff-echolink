// RELEASE_NOTES.md, embedded as ESP-IDF's EMBED_TXTFILES does: the bytes and a
// NUL between _binary_RELEASE_NOTES_md_start and _binary_RELEASE_NOTES_md_end.
    .section .rodata
    .global _binary_RELEASE_NOTES_md_start
    .global _binary_RELEASE_NOTES_md_end
    .balign 4
_binary_RELEASE_NOTES_md_start:
    .incbin RELEASE_NOTES_MD
    .byte 0
_binary_RELEASE_NOTES_md_end:
    .section .note.GNU-stack,"",%progbits

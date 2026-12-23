/* names.txt in the program (scripts/names.py) */
    .section .rodata
    .global psx_pogue_names, psx_pogue_names_end
psx_pogue_names:
    .incbin "names.txt"
psx_pogue_names_end:
    .byte 0
    .section .note.GNU-stack,"",@progbits

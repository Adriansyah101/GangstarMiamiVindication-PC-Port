#ifdef _WIN32
    .section .rdata,"dr"
    .globl _gmv_art_blob
    .globl _gmv_art_blob_end
_gmv_art_blob:
#ifdef GMV_ART_FILE
    .incbin GMV_ART_FILE
#endif
_gmv_art_blob_end:
#else
    .section .rodata
    .globl gmv_art_blob
    .globl gmv_art_blob_end
gmv_art_blob:
#ifdef GMV_ART_FILE
    .incbin GMV_ART_FILE
#endif
gmv_art_blob_end:
    .section .note.GNU-stack,"",@progbits
#endif

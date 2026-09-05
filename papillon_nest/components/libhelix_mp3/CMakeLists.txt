# libhelix MP3 decoder, vendored from chmorgan/libhelix-mp3 (master, RPSL 1.0).
# Layout mirrors the esp-libhelix-mp3 component: decoder core in src/, integer
# "real" fixed-point sources in src/real/, public headers in src/pub/.
idf_component_register(
    SRCS
        "src/mp3dec.c"
        "src/mp3tabs.c"
        "src/real/bitstream.c"
        "src/real/buffers.c"
        "src/real/dct32.c"
        "src/real/dequant.c"
        "src/real/dqchan.c"
        "src/real/huffman.c"
        "src/real/hufftabs.c"
        "src/real/imdct.c"
        "src/real/polyphase.c"
        "src/real/scalfact.c"
        "src/real/stproc.c"
        "src/real/subband.c"
        "src/real/trigtabs.c"
    INCLUDE_DIRS "src/pub"
    PRIV_INCLUDE_DIRS "src/real")

# Upstream component blocks these warnings; keep behaviour identical.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-but-set-variable)

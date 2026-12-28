# Hardware references

- [NEC VR4300 series user's manual](https://n64dev.org/p/U10504EJ7V0UMJ1.pdf) covers the instruction set, branch behavior, register widths, the TLB and coprocessors.
- [N64 memory map and registers](https://fileformats.org/code/firmware/n64/memory-map/) covers address ranges and hardware register names.
- [N64 hardware documentation](https://n64.readthedocs.io/) covers platform registers and controller communication.
- [RDP command reference](https://hcs64.com/files/RDP_COMMANDS.pdf) describes graphics fields, texture coordinates and fixed-point conventions.
- [Hack64's RCP structure reference](https://hack64.net/wiki/doku.php?id=rcpstructs) describes task, matrix and vertex layouts.
- The [RSP Programmer's Guide](https://ultra64.ca/files/documentation/silicon-graphics/SGI_Nintendo_64_RSP_Programmers_Guide.pdf) describes scalar instructions, vector lanes, flags, accumulator slices and SP transfers.
- [Audio Interface DMA and timing](https://danielcosenza.com/posts/rg-n64-audio-interface-dma-fifo/) describes the two-entry FIFO, interrupt edge and divider. The [Linux N64 driver](https://linux.googlesource.com/linux/kernel/git/torvalds/linux/%2B/2b414a95b8f7307d42173ba9e580d6d3e2bcbfce/sound/mips/snd-n64.c) gives the NTSC DAC clock constant.
- SDL documents [device stream startup](https://wiki.libsdl.org/SDL3/SDL_OpenAudioDeviceStream) and [queued input byte counts](https://wiki.libsdl.org/SDL3/SDL_GetAudioStreamQueued).

These references inform the implementation. No SDK headers, firmware, commercial game code or third-party compiler implementation is included.

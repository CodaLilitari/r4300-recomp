# Working on r4300-recomp

Keep the toolkit independent of any title. Put cartridge identification, game addresses, overlays, hooks and frame captures in the client project. Put compiled files, private test images and generated C in dedicated work directories outside Git.

Use original implementations and public hardware documentation. Do not import emulator, commercial SDK, game or other recompiler source. Portability targets are C11 and Python 3.10+ with the standard library.

Add a synthetic test when extending the decoder, code generator or runtime. Run `python -B -m unittest discover -s tests -v`. State separately what came from analysis, what ran, which devices were modeled or skipped and what remains unverified. Unknown behavior must remain visible in diagnostics. Preserve the notices for all contributors.

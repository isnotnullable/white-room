# Clean-room policy

This project is MIT licensed. To keep it that way, every contributor follows
these rules. They apply to code, shaders, documentation and assets.

1. **No copyleft source for the same subsystem.** Do not read GPL or LGPL
   source code (for example GIMP, GEGL, babl, Krita, MyPaint, Inkscape) for
   any subsystem you work on here. Using those programs as an end user is fine.
2. **Allowed sources.** Public file-format specifications, standards documents
   (W3C Compositing and Blending, ICC, PNG, TIFF 6.0, OpenEXR, KTX2,
   OpenRaster, Adobe's published PSD specification), textbooks, published
   papers, and code under MIT, BSD, zlib, Apache 2.0 or public-domain terms.
3. **Provenance in every PR.** Add a line to the PR description:
   `Provenance: <specs, papers or permissive sources used>`.
4. **No borrowed identity.** No names, icons, splash art, palettes, brushes or
   UI text from other editors. Common keyboard shortcuts and general UI
   conventions are fine.
5. **Formats only documented in copyleft repositories** (for example XCF) are
   implemented only from a plain-language spec written by a different person,
   who then does not write the implementation.
6. **Dependencies** must be permissively licensed. Copyleft dependencies,
   including LGPL, are rejected at review.

## Attestation

By opening a pull request you confirm: "I wrote this contribution from the
sources listed in its provenance line, and I have not read copyleft source
code for this subsystem."

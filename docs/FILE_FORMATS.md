# File formats

| Type | Open | Save | Notes |
| --- | --- | --- | --- |
| `.ora` project | yes | yes | Keeps everything in a fixed-size or seamless image |
| `.iem` project | yes | yes | Keeps everything on an infinite canvas |
| PNG | yes | yes | |
| JPEG | yes | yes | Saved at quality 92, no transparency |
| PSD | yes, also PSB | yes | Layers, see below |
| TIFF | yes | yes | Saved with Deflate compression, which loses nothing |
| WebP | yes | yes | Saved lossless, up to 16383 pixels on a side |
| GIF | yes | yes | Saved with up to 256 colours, transparency is on or off |
| BMP, TGA | yes | yes | BMP has no transparency |
| SVG, SVGZ | yes | no | Becomes pixels |
| Raw photos | yes | no | See below |

The editor works in sRGB, with 8 or 16 bits per channel. Each image has its own
depth: see "Colour depth" below. Images with 32 bits, CMYK or Lab are converted,
and embedded colour profiles are not applied yet, so colours of such files can
look a little different. After opening a file that had
to be simplified, Ctrl+S asks for a name instead of writing over it.

The print resolution (DPI) is kept in `.ora`, PNG, JPEG, PSD, TIFF and BMP files.
WebP, GIF, TGA and `.iem` files do not hold it.

## Colour depth

You choose the depth of a new image in File > New, and change that of an open one
under Image > Colour depth, which can be undone. A file with more than 8 bits per
channel opens as a 16-bit image. So do DNG photos that are developed from the
sensor data.

A 16-bit image keeps all its bits in `.ora`, `.iem`, PNG, PSD and TIFF files.
JPEG, WebP, GIF, BMP and TGA hold 8 bits, so saving there counts as exporting a
copy. Layer masks and selections always have 8 bits.

Going from 16 to 8 bits adds a very fine pattern (dithering), so that smooth
gradients do not turn into bands.

`.iem` files with 16 bits need this version of the editor or a newer one. Other
programs that read `.ora` get the 16-bit layers as 16-bit PNG files.

## PSD

Kept in both directions: layers, groups, layer masks, names, opacity,
visibility, clipping, all blend modes that Photoshop has, and levels, curves, invert,
threshold and posterize adjustments. Hue/saturation is kept too; brightness and
contrast is written as a curve with the same effect.

When opening:

- Text, smart objects and shapes become pixels. Layer effects and other
  adjustments are left out.
- Layers are blended as sRGB values, as in Photoshop. If linear light matches the
  picture in the file better, that is used instead.
- When the result looks different from the picture saved in the file, that
  picture is added as a hidden top layer named "Original look".

When saving, text layers become pixels. Use `.ora` to keep them as text. The
editor's own blend modes (Soft darken, Soft lighten, Exposure, Local contrast,
Shade, Tint and Tone) are written as the most similar mode that PSD has.

Images set to **Image > Blend layers in > Linear light** can look different in
other programs, which blend sRGB values.

## TIFF

Strips and tiles, 1 to 32 bits per channel, floating point, palettes, CMYK, Lab
and YCbCr, BigTIFF, with LZW, Deflate, PackBits, JPEG or fax compression. Only the
first page is opened. Not supported: LogLuv, CMYK with JPEG compression, and the
WebP, ZSTD, LZMA and JBIG compressions. Layers that Photoshop puts into a TIFF
are not read.

## SVG

Shapes, gradients, patterns, clipping, masks, styles and text with installed
fonts. Filter effects and linked picture files are left out. Drawings smaller
than 512 pixels are enlarged by a whole number.

## Raw photos

**DNG** is developed from the sensor data: white balance, colour, exposure and a
tone curve, with standard settings. This includes phones and cameras that write
DNG, and Apple ProRAW with lossless JPEG data. Lens corrections other than
brightness fall-off are not applied.

**CR2, CR3, NEF, ARW, RAF, ORF, RW2 and other makers' formats** open as the JPEG
picture that the camera put into the file. It has the camera's own look and is
often full size, but some cameras store a smaller one, and the extra range of
the sensor data is not there. These formats have no public description, and the
known readers are under licences this project cannot use (see
[CLEANROOM.md](../CLEANROOM.md)). Adobe's free DNG Converter turns such files
into DNG.

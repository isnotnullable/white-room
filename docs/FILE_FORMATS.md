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
| PDF | no | yes | One page with the flat picture, see below |
| SVG, SVGZ | yes | no | Becomes pixels |
| Raw photos | yes | no | See below |

The editor works with 8 bits per channel in sRGB. Images with 16 or 32 bits,
CMYK or Lab are converted, and embedded colour profiles are not applied yet, so
colours of such files can look a little different. After opening a file that had
to be simplified, Ctrl+S asks for a name instead of writing over it.

The print resolution (DPI) is kept in `.ora`, PNG, JPEG, PSD, TIFF and BMP files.
It sets the page size of a PDF. WebP, GIF, TGA and `.iem` files do not hold it.

## PSD

Kept in both directions: layers, groups, layer masks, names, opacity,
visibility, the blend modes the editor has, and levels, curves, invert,
threshold and posterize adjustments. Hue/saturation is kept too; brightness and
contrast is written as a curve with the same effect.

When opening:

- Text, smart objects and shapes become pixels. Layer effects, other blend modes
  and other adjustments are left out.
- Clipped layers get a mask with the same effect.
- When the result looks different from the picture saved in the file, that
  picture is added as a hidden top layer named "Original look".

When saving, text layers become pixels. Use `.ora` to keep them as text.

Layers are blended in linear light, so soft edges and see-through layers can
look slightly different in a program that blends otherwise.

## TIFF

Strips and tiles, 1 to 32 bits per channel, floating point, palettes, CMYK, Lab
and YCbCr, BigTIFF, with LZW, Deflate, PackBits, JPEG or fax compression. Only the
first page is opened. Not supported: LogLuv, CMYK with JPEG compression, and the
WebP, ZSTD, LZMA and JBIG compressions. Layers that Photoshop puts into a TIFF
are not read.

## PDF

File > Save as / Export writes a PDF with one page that is exactly as large as
the picture at its print resolution, so an A4 image at 300 DPI becomes an A4
page. Images without a resolution count as 96 DPI. Set it under Image > Image
size.

The picture is stored without loss and keeps its transparency. Everything is
flattened: layers are merged, and text becomes pixels, so it cannot be searched
or selected and no font is put into the file. Photos make large files, about as
large as a TIFF. An infinite canvas exports the current view, a seamless texture
one tile.

A PDF cannot be opened again in the editor, so exporting one does not count as
saving. Keep an `.ora` or `.iem` file as well.

Very small and very large images can get a page of another size: at least 3
points (about 1 mm) on the short side, and pages over 200 inches need a reader
that knows PDF 1.6.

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

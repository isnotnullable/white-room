# File formats

| Type | Open | Save | Notes |
| --- | --- | --- | --- |
| `.ora` project | yes | yes | Keeps everything in a fixed-size or seamless image |
| `.iem` project | yes | yes | Keeps everything on an infinite canvas |
| PNG | yes | yes | |
| JPEG | yes | yes | Saved at quality 92, no transparency |
| PSD | yes, also PSB | yes | Layers, see below |
| TIFF | yes | yes | Saved with Deflate compression, which loses nothing |
| OpenEXR (`.exr`) | yes | yes | Light in 32 bits, with transparency. Saved as 32-bit floats |
| Radiance HDR (`.hdr`) | yes | yes | Light with 8 bits and a shared exponent, on white |
| WebP | yes | yes | Saved lossless, up to 16383 pixels on a side |
| GIF | yes | yes | Saved with up to 256 colours, transparency is on or off |
| BMP, TGA | yes | yes | BMP has no transparency |
| PDF | no | yes | One page with the flat picture, see below |
| SVG, SVGZ | yes | no | Becomes pixels |
| Raw photos | yes | no | See below |

Each image has its own depth and its own RGB colour profile: see "Colour depth"
and "Colour profiles" below. Images in CMYK, Lab or greyscale are converted to
RGB when they open. After opening a file that had to be simplified in this way, Ctrl+S asks for a name instead of writing over it.

The print resolution (DPI) is kept in `.ora`, PNG, JPEG, PSD, TIFF and BMP files.
It sets the page size of a PDF. WebP, GIF, TGA and `.iem` files do not hold it.

## Colour depth

You choose the depth of a new image in File > New, and change that of an open one
under Image > Colour depth, which can be undone. A file with more than 8 bits per
channel opens as a 16-bit image. So do DNG photos that are developed from the
sensor data. EXR, HDR, and TIFF and PSD files with 32-bit light open with 32 bits.

A 16-bit image keeps all its bits in `.ora`, `.iem`, PNG, PSD and TIFF files.
JPEG, WebP, GIF, BMP and TGA hold 8 bits, so saving there counts as exporting a
copy. Layer masks and selections always have 8 bits.

A 32-bit image holds light brighter than white (HDR), up to 4096 times. It keeps
all of it in `.ora`, `.iem`, PSD, TIFF and EXR files. PNG gets 16 bits, and what is
brighter than white is cut off there. View > Soft proof and exposure shows what is
in the lights and shadows without changing the image. EXR, HDR, and 32-bit TIFF and PSD
files hold numbers in proportion to light, as other programs expect.

Going to 8 bits adds a very fine pattern (dithering), so that smooth
gradients do not turn into bands.

`.iem` files with 32 bits or a colour profile need this version of the editor or a
newer one. Other programs that read `.ora` get the 16-bit layers as 16-bit PNG
files, and those with 32 bits as 8-bit PNG files next to the full ones.

## Colour profiles

A profile says what the numbers in an image look like. RGB profiles in PNG, JPEG,
TIFF, PSD and WebP files are read, used on the screen, and written again. EXR files
can name their primaries, which count as well. Images without a profile are sRGB.

- **Image > Colour profile** converts to another profile (the look stays) or
  assigns one (the numbers stay). sRGB, Display P3, a profile compatible with
  Adobe RGB (1998), Rec. 2020 and ProPhoto are built in, and any RGB `.icc` file works.
- **View > Soft proof and exposure** shows the image as a printer would print it, and
  can mark in grey what it cannot print. Two CMYK papers are built in, coated paper
  in Europe (FOGRA39) and in the US (GRACoL); a print shop can give you others.
- **File > Export for print** writes a flat TIFF file in CMYK, Lab, grey or another
  RGB profile, with 8 bits per channel, or 16 if the image has more.
- The fields below the colour wheel can show a colour as CMYK or Lab. Click on
  the letters in front of them.
- **Edit > Settings > Use the screen's colour profile** fits what you see to the
  profile of the screen on Windows and Linux. On a Mac the system takes care of it.

Layers are always RGB. There is no editing of the separate C, M, Y and K plates:
files in CMYK, Lab or greyscale become sRGB when they open, through their own profile, or
FOGRA39 for CMYK files without one. Saving over such a file is not offered.

GIF, BMP, TGA, PDF, EXR and HDR files are converted to sRGB colours when they are
saved. Pictures that are added to an image are converted to its profile.

## Guides

`.ora` projects and PSD files keep them. Other types leave them out, also when
Ctrl+S writes straight back to a PNG.

## PSD

Kept in both directions:

- Layers, groups, layer masks, names, opacity, visibility, clipping, guides and all
  blend modes that Photoshop has.
- Type layers: the text stays text, with its fonts, sizes, colours, spacing,
  alignment and paragraph box. The pixels in the file show until you edit it.
- Layer effects: drop shadow, inner shadow, outer glow, inner glow, colour overlay,
  bevel and emboss, and stroke.
- Adjustments, all of them. White balance has no PSD form and is written as curves.
- Smart objects: they show as pixels, and the embedded object stays in the file
  as long as you do not paint on that layer. There is no editing of its contents.

Some of this is written twice: once as Photoshop has it, and once in a block that
only White Room reads, so that nothing is rounded to Photoshop's forms. This
covers adjustments (whose maths differ a little between the two), and text and
shapes. If another program changes the layer, what it wrote counts.

Not kept, and listed in a message when you open the file:

- Warped text, vertical text and text on a path become pixels, and so do vector
  shapes made elsewhere.
- Gradient and pattern overlays, satin, gradient strokes, effects on groups and
  second copies of an effect are left out. Editing text loses super- and
  subscript, stretched letters, outlines and all-capitals.
- Colour lookup adjustments and gradient and pattern fills.

When saving, shapes and text on a path are pixels to other programs, and editable
filters are applied to the pixels (use `.ora` to keep them). 3D models, shaders
and AI generation settings are not written. The editor's own blend modes (Soft
darken, Soft lighten, Exposure, Local contrast, Shade, Tint and Tone) are written
as the most similar mode that PSD has.

Layers are blended as sRGB values, as in Photoshop. If linear light matches the
picture in the file better, that is used instead. When the result looks different
from the picture saved in the file, that picture is added as a hidden top layer
named "Original look".

The text and effect blocks have been checked with two independent readers
(ag-psd and psd-tools), not with Photoshop itself.

32-bit PSD files are written with 32 bits. Photoshop blends their layers in linear
light, and so does the editor when it opens one.

Images set to **Image > Blend layers in > Linear light** can look different in
other programs, which blend sRGB values.

## TIFF

Strips and tiles, 1 to 32 bits per channel, floating point, palettes, CMYK, Lab
and YCbCr, BigTIFF, with LZW, Deflate, PackBits, JPEG or fax compression. Only the
first page is opened. Not supported: LogLuv, and the WebP, ZSTD, LZMA and JBIG compressions. Layers that Photoshop puts into a TIFF
are not read.

## OpenEXR and Radiance HDR

EXR files with 16-bit or 32-bit numbers and every usual compression open, except
DWA. With B44 compression only 16-bit numbers work. Of files with several layers or parts, the plain
colours or the first layer open. Subsampled channels are not supported.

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

## Layer effects in projects

A layer's effects are in the attribute `iem:effects` of its `<layer>`: entries
separated by `; `, each a name (`drop-shadow`, `outer-glow`, `inner-shadow`,
`inner-glow`, `overlay`, `bevel`, `stroke`) and 17 numbers: on, blend mode,
position or kind, opacity, size, distance (bevel: height of the light), angle,
spread (bevel: depth), soften, shadow opacity, shadow blend mode, then the
colour and the bevel's shadow colour as red, green and blue from 0 to 255.
Unknown names are skipped.

## Text in projects

A text layer is stored as its pixels and, so that it can be edited again, as
attributes of its `<layer>`: `iem:text` (the string), `iem:font`,
`iem:text-x`, `iem:text-y`, `iem:text-size`, `iem:text-line`,
`iem:text-align` (0 left, 1 centre, 2 right, 3 justify) and `iem:text-colour`.

A text with more than that has `iem:text-rich` too: `1`, then numbers in
millionths, separated by spaces, in this order: flags (1 bold, 2 italic,
4 underline, 8 strike out), letter spacing, baseline shift, paragraph gap, box
width and height, the four numbers of the turn and skew, the number of path
points, whether the path runs backwards, the start along the path, the number of
further fonts and the number of runs of style. Then each path point (x, y, in x,
in y, out x, out y, flags), each further font as its length, a colon and its
name, and each run (first byte, font, size, letter spacing, baseline shift, red,
green, blue, flags). Font 0 is `iem:font`. An infinite project (`.iem`, version
6 and on) stores the same string.

## Editable filters in projects

A layer's filters are in the attribute `iem:filters` of its `<layer>`, in the
order they are applied, separated by `; `. Each is a name (`gaussian`, `box`,
`motion`, `spin`, `zoom`, `lens`, `surface`, `sharpen`, `high-pass`, `noise`,
`denoise`, `median`, `twirl`, `bulge`, `ripples`, `waves`, `polar`, `pixelate`),
then 1 if it is switched off and 0 if not, then its 6 settings. Unknown names are
skipped. The layer's picture in the file is the one without the filters. PSD files
get the filtered pixels.

## Actions

A recorded action is an INI file, one for each action, in the `actions` folder
of the program's settings folder ("Open the folder of actions" in the Actions
window shows it). It can be edited by hand and passed on.

```ini
; A White Room action. One part for each step, made in this order.
[action]
format = 1

[step 1]
do = set
title = Gaussian blur
add-filter = Gaussian blur|0|4 0 0 0 0 0

[step 2]
do = turn-image
title = Rotate image
way = right
```

`do` says what a step does and `title` is what lists show. The other lines are
the step's values. Lines starting with `;` or `#` are comments. A value that is
missing or wrong stops the action with the number of the step.

A step is about the layer that is active when it runs. `layer = -1` means the
one below that, `layer = 1` the one above, and `layer-name` helps to find it in
a picture with other layers. `mask = yes` means the step works on the layer's
mask.

Positions and sizes are pixels. Two things follow the picture: a `resize` with
`keep-shape = yes` scales the longer side to the recorded length and keeps the
picture's own shape, and `canvas-size` keeps the same edge or middle in place.
Turning and scaling a layer happen about the middle of its content.

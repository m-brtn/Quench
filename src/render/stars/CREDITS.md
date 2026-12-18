# Star positions and photometry

`Catalog.inc` is adapted from [HYG 4.1](https://github.com/astronexus/HYG-Database/blob/main/hyg/README.md)
by David Nash / Astronexus. The source data and this derived table are licensed under
[Creative Commons Attribution-ShareAlike 4.0 International](https://creativecommons.org/licenses/by-sa/4.0/).

The table excludes the Sun, objects fainter than apparent magnitude 6.3 and stars below the
chosen horizon. It projects equatorial positions for latitude 25° N and local sidereal time
01h48m, then quantizes positions, apparent magnitudes and B−V indices. Missing indices use 0.4.

To regenerate, download [hygdata_v41.csv](https://raw.githubusercontent.com/astronexus/HYG-Database/main/hyg/CURRENT/hygdata_v41.csv)
and run `python3 tools/star_catalog.py path/to/hygdata_v41.csv` from the repository root.

## Lunar albedo

`LunarAlbedo.inc` is a grayscale orthographic lookup derived from the 2019
[NASA CGI Moon Kit](https://science.nasa.gov/svs/cgi-moon-kit/) by NASA's
Scientific Visualization Studio. Source data from the Lunar Reconnaissance
Orbiter Camera (NASA/GSFC/Arizona State University) and LOLA (NASA/GSFC/MIT).
The lunar data are independent of the HYG catalogue. See
[NASA media guidelines](https://www.nasa.gov/nasa-brand-center/images-and-media/).

Download [lroc_color_poles_2k.tif](https://assets.science.nasa.gov/content/dam/science/cds/svs/a000000/a004700/a004720/lroc_color_poles_2k.tif)
and run `node tools/lunar_albedo.mjs path/to/lroc_color_poles_2k.tif` with FFmpeg on PATH.
The tool checks the original digest and averages 12 × 12 samples per output texel.

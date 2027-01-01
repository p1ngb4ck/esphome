# Credits

## ESP32-P4-DSI-Support-Hub (embenix)

The display models `LUCKFOX-5INCH-DSI-TOUCHSCREEN` (luckfox.py), `BUYDISPLAY-ER-TFT050-10` and
`BUYDISPLAY-ER-TFTV050A3-1` (buydisplay.py), `ELECROW-DSI05379I` (elecrow.py), `RPI-5INCH-V2`, `RPI-7INCH-V2` and the
TC358762 / ATTINY88 sequence of `attiny_bridge_sequence` (raspberrypi.py) take their timings, init sequences and bridge
sequences from ESP32-P4-DSI-Support-Hub by Yasir K. Qureshi: https://github.com/embenix/ESP32-P4-DSI-Support-Hub
(the Elecrow 5" panel file there was contributed by Nobby, the BuyDisplay ER-TFTV050A3-1 file by akares).
`AMELIN-AML070JGI50-07403L` (amelin.py) takes the values of Espressif's esp_lcd_ek79007 (Apache-2.0,
https://github.com/espressif/esp-iot-solution/tree/master/components/display/lcd/esp_lcd_ek79007) with the lane bit rate
of that repository's Amelin panel file.

MIT License

Copyright (c) 2025 Yasir K. Qureshi

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

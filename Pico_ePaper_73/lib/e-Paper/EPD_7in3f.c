/*****************************************************************************
* | File      	:   EPD_7in3f.c
* | Author      :   Waveshare team
* | Function    :   7.3inch e-Paper (F) Driver
* | Info        :
*----------------
* |	This version:   V1.0
* | Date        :   2022-08-04
* | Info        :
* -----------------------------------------------------------------------------
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documnetation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to  whom the Software is
# furished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS OR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.
#
******************************************************************************/
#include "EPD_7in3f.h"
#include <stdlib.h>
#include <string.h>

/******************************************************************************
function :	Software reset
parameter:
******************************************************************************/
/* Serial log of a dead panel: it answers a boot, then goes silent, and a
   300 ms power cycle does not bring it back, but about 20 s with power off
   does. The panel supply decays slowly, and any pin held high keeps the
   controller alive through its input protection. So when the panel is off,
   every panel pin goes low, and the power-off lasts seconds, not milliseconds.
   The e-paper keeps its image without power. */
int g_epd_off_ms = 1500;            /* power-off time before each page; retries raise it */
static int g_epd_off;               /* 1 while EPD_POWER_EN is low */
static uint64_t g_epd_off_us;       /* when it went low */

static void EPD_7IN3F_Delay(uint32_t ms)    /* watchdog-safe long delay */
{
    while (ms > 0) {
        uint32_t step = ms > 1000 ? 1000 : ms;
        DEV_Delay_ms(step);
        ms -= step;
    }
}

void EPD_7IN3F_PowerDown(void)
{
    gpio_set_function(EPD_CLK_PIN, GPIO_FUNC_SIO);
    gpio_set_function(EPD_MOSI_PIN, GPIO_FUNC_SIO);
    gpio_set_function(EPD_RST_PIN, GPIO_FUNC_SIO);
    gpio_set_function(EPD_DC_PIN, GPIO_FUNC_SIO);
    gpio_set_function(EPD_CS_PIN, GPIO_FUNC_SIO);
    const int outs[] = {EPD_CLK_PIN, EPD_MOSI_PIN, EPD_RST_PIN, EPD_DC_PIN, EPD_CS_PIN};
    for (unsigned i = 0; i < sizeof outs / sizeof outs[0]; i++) {
        gpio_set_dir(outs[i], GPIO_OUT);
        gpio_put(outs[i], 0);
    }
    gpio_set_function(EPD_BUSY_PIN, GPIO_FUNC_SIO);
    gpio_set_dir(EPD_BUSY_PIN, GPIO_IN);
    gpio_disable_pulls(EPD_BUSY_PIN);
    gpio_put(EPD_POWER_EN, 0);
    g_epd_off = 1;
    g_epd_off_us = time_us_64();
}

/* Make sure the panel has been unpowered for at least off_ms, then power it
   up, put the SPI pins back and pulse reset. */
static void EPD_7IN3F_Wake(int off_ms)
{
    if (!g_epd_off)
        EPD_7IN3F_PowerDown();
    int64_t elapsed = (int64_t)(time_us_64() - g_epd_off_us) / 1000;
    int64_t left = off_ms - elapsed;
    printf("e-Paper power cycle: off %d ms (already %lld ms)\r\n", off_ms, (long long)elapsed);
    if (left > 0)
        EPD_7IN3F_Delay((uint32_t)left);

    gpio_set_function(EPD_CLK_PIN, GPIO_FUNC_SPI);
    gpio_set_function(EPD_MOSI_PIN, GPIO_FUNC_SPI);
    gpio_put(EPD_CS_PIN, 1);
    gpio_put(EPD_POWER_EN, 1);
    g_epd_off = 0;
    DEV_Delay_ms(100);
    DEV_Digital_Write(EPD_RST_PIN, 1);
    DEV_Delay_ms(10);
    DEV_Digital_Write(EPD_RST_PIN, 0);
    DEV_Delay_ms(50);
    DEV_Digital_Write(EPD_RST_PIN, 1);
    DEV_Delay_ms(20);
}

/******************************************************************************
function :	send command
parameter:
     Reg : Command register
******************************************************************************/
static void EPD_7IN3F_SendCommand(UBYTE Reg)
{
    DEV_Digital_Write(EPD_DC_PIN, 0);
    DEV_Digital_Write(EPD_CS_PIN, 0);
    DEV_SPI_WriteByte(Reg);
    DEV_Digital_Write(EPD_CS_PIN, 1);
}

/******************************************************************************
function :	send data
parameter:
    Data : Write data
******************************************************************************/
static void EPD_7IN3F_SendData(UBYTE Data)
{
    DEV_Digital_Write(EPD_DC_PIN, 1);
    DEV_Digital_Write(EPD_CS_PIN, 0);
    DEV_SPI_WriteByte(Data);
    DEV_Digital_Write(EPD_CS_PIN, 1);
}

/******************************************************************************
function :	Wait until the busy_pin goes LOW
parameter:
******************************************************************************/
uint32_t EPD_7IN3F_RefreshMs;

/* BUSY is LOW while the panel works, HIGH when idle. After a command the pin
   can take a moment to fall and the low pulse can be very short, so poll
   fast. Wait up to window_ms for it to fall, then until it rises again.
   Returns how long the panel was busy (at least 1), or 0 if it never fell. */
static uint32_t EPD_7IN3F_BusyCycle(const char *what, uint32_t window_ms)
{
    absolute_time_t t0 = get_absolute_time();
    int fell = 0;
    while (absolute_time_diff_us(t0, get_absolute_time()) < (int64_t)window_ms * 1000) {
        if (!DEV_Digital_Read(EPD_BUSY_PIN)) {
            fell = 1;
            break;
        }
        sleep_us(100);
    }
    if (!fell) {
        printf("e-Paper %s: busy never went low (%lu ms)\r\n", what, (unsigned long)window_ms);
        watchdog_update();
        return 0;
    }
    absolute_time_t t1 = get_absolute_time();
    uint32_t cnt = 0;
    while (!DEV_Digital_Read(EPD_BUSY_PIN)) {
        DEV_Delay_ms(5);
        if (++cnt > 10000) {
            printf("e-Paper %s: busy force release after 50 s\r\n", what);
            break;
        }
    }
    uint32_t ms = (uint32_t)(absolute_time_diff_us(t1, get_absolute_time()) / 1000);
    if (ms == 0)
        ms = 1;
    printf("e-Paper %s: busy %lu ms\r\n", what, (unsigned long)ms);
    return ms;
}
/******************************************************************************
function :	Turn On Display
parameter:
******************************************************************************/
static void EPD_7IN3F_TurnOnDisplay(void)
{
    EPD_7IN3F_SendCommand(0x04); // POWER_ON
    EPD_7IN3F_BusyCycle("power on", 500);       // short pulse, may be missed

    EPD_7IN3F_SendCommand(0x12); // DISPLAY_REFRESH
    EPD_7IN3F_SendData(0x00);
    EPD_7IN3F_RefreshMs = EPD_7IN3F_BusyCycle("refresh", 3000);
    if (EPD_7IN3F_RefreshMs == 0)
        return;                                 // refresh never started

    EPD_7IN3F_SendCommand(0x02); // POWER_OFF
    EPD_7IN3F_SendData(0X00);
    EPD_7IN3F_BusyCycle("power off", 1000);
}

/******************************************************************************
function :	Initialize the e-Paper register
parameter:
******************************************************************************/
void EPD_7IN3F_Init(void)
{
	EPD_7IN3F_Wake(g_epd_off_ms);
	EPD_7IN3F_BusyCycle("reset", 500);          // controller boot pulse
	DEV_Delay_ms(100);

	EPD_7IN3F_SendCommand(0xAA);    // CMDH
	EPD_7IN3F_SendData(0x49);
	EPD_7IN3F_SendData(0x55);
	EPD_7IN3F_SendData(0x20);
	EPD_7IN3F_SendData(0x08);
	EPD_7IN3F_SendData(0x09);
	EPD_7IN3F_SendData(0x18);

	EPD_7IN3F_SendCommand(0x01);
	EPD_7IN3F_SendData(0x3F);
	EPD_7IN3F_SendData(0x00);
	EPD_7IN3F_SendData(0x32);
	EPD_7IN3F_SendData(0x2A);
	EPD_7IN3F_SendData(0x0E);
	EPD_7IN3F_SendData(0x2A);

	EPD_7IN3F_SendCommand(0x00);
	EPD_7IN3F_SendData(0x5F);
	EPD_7IN3F_SendData(0x69);

	EPD_7IN3F_SendCommand(0x03);
	EPD_7IN3F_SendData(0x00);
	EPD_7IN3F_SendData(0x54);
	EPD_7IN3F_SendData(0x00);
	EPD_7IN3F_SendData(0x44); 

	EPD_7IN3F_SendCommand(0x05);
	EPD_7IN3F_SendData(0x40);
	EPD_7IN3F_SendData(0x1F);
	EPD_7IN3F_SendData(0x1F);
	EPD_7IN3F_SendData(0x2C);

	EPD_7IN3F_SendCommand(0x06);
	EPD_7IN3F_SendData(0x6F);
	EPD_7IN3F_SendData(0x1F);
	EPD_7IN3F_SendData(0x1F);
	EPD_7IN3F_SendData(0x22);

	EPD_7IN3F_SendCommand(0x08);
	EPD_7IN3F_SendData(0x6F);
	EPD_7IN3F_SendData(0x1F);
	EPD_7IN3F_SendData(0x1F);
	EPD_7IN3F_SendData(0x22);

	EPD_7IN3F_SendCommand(0x13);    // IPC
	EPD_7IN3F_SendData(0x00);
	EPD_7IN3F_SendData(0x04);

	EPD_7IN3F_SendCommand(0x30);
	EPD_7IN3F_SendData(0x3C);

	EPD_7IN3F_SendCommand(0x41);     // TSE
	EPD_7IN3F_SendData(0x00);

	EPD_7IN3F_SendCommand(0x50);
	EPD_7IN3F_SendData(0x3F);

	EPD_7IN3F_SendCommand(0x60);
	EPD_7IN3F_SendData(0x02);
	EPD_7IN3F_SendData(0x00);

	EPD_7IN3F_SendCommand(0x61);
	EPD_7IN3F_SendData(0x03);
	EPD_7IN3F_SendData(0x20);
	EPD_7IN3F_SendData(0x01); 
	EPD_7IN3F_SendData(0xE0);

	EPD_7IN3F_SendCommand(0x82);
	EPD_7IN3F_SendData(0x1E); 

	EPD_7IN3F_SendCommand(0x84);
	EPD_7IN3F_SendData(0x00);

	EPD_7IN3F_SendCommand(0x86);    // AGID
	EPD_7IN3F_SendData(0x00);

	EPD_7IN3F_SendCommand(0xE3);
	EPD_7IN3F_SendData(0x2F);

	EPD_7IN3F_SendCommand(0xE0);   // CCSET
	EPD_7IN3F_SendData(0x00); 

	EPD_7IN3F_SendCommand(0xE6);   // TSSET
	EPD_7IN3F_SendData(0x00);
	
}

/******************************************************************************
function :	Debug probe, driven by the serial `panel` command.
	pins            print the panel and SPI pin state
	spi             restart the SPI block and pin functions
	probe [off_ms]  power cycle, init, and see if POWER_ON makes BUSY go low
	power [0|1]     drive EPD_POWER_EN by hand
******************************************************************************/
void EPD_7IN3F_PinReport(void)
{
    printf("panel pins: busy=%d rst=%d cs=%d dc=%d en=%d | vbus=%d chg=%d rtcint=%d\r\n",
           gpio_get(EPD_BUSY_PIN), gpio_get(EPD_RST_PIN), gpio_get(EPD_CS_PIN),
           gpio_get(EPD_DC_PIN), gpio_get(EPD_POWER_EN), gpio_get(VBUS),
           gpio_get(CHARGE_STATE), gpio_get(RTC_INT));
    printf("panel funcs: clk=%d mosi=%d rst=%d dc=%d cs=%d busy=%d en=%d (1=spi 5=sio) | spi1 cr1=0x%lx sr=0x%lx\r\n",
           (int)gpio_get_function(EPD_CLK_PIN), (int)gpio_get_function(EPD_MOSI_PIN),
           (int)gpio_get_function(EPD_RST_PIN), (int)gpio_get_function(EPD_DC_PIN),
           (int)gpio_get_function(EPD_CS_PIN), (int)gpio_get_function(EPD_BUSY_PIN),
           (int)gpio_get_function(EPD_POWER_EN),
           (unsigned long)spi1_hw->cr1, (unsigned long)spi1_hw->sr);
}

void EPD_7IN3F_Debug(const char *arg)
{
    int ms = 0;
    if (!arg || !arg[0] || strncmp(arg, "pins", 4) == 0) {
        EPD_7IN3F_PinReport();
    } else if (strncmp(arg, "spi", 3) == 0) {
        spi_deinit(EPD_SPI_PORT);
        spi_init(EPD_SPI_PORT, 8000 * 1000);
        gpio_set_function(EPD_CLK_PIN, GPIO_FUNC_SPI);
        gpio_set_function(EPD_MOSI_PIN, GPIO_FUNC_SPI);
        printf("spi1 restarted\r\n");
        EPD_7IN3F_PinReport();
    } else if (strncmp(arg, "power", 5) == 0) {
        int on = (arg[5] == ' ' && arg[6] == '0') ? 0 : 1;
        DEV_Digital_Write(EPD_POWER_EN, on);
        printf("EPD_POWER_EN = %d\r\n", on);
        EPD_7IN3F_PinReport();
    } else if (strncmp(arg, "probe", 5) == 0) {
        if (arg[5] == ' ') ms = atoi(arg + 6);
        if (ms <= 0) ms = 300;
        EPD_7IN3F_PinReport();
        EPD_7IN3F_Wake(ms);
        EPD_7IN3F_BusyCycle("probe reset", 500);
        DEV_Delay_ms(100);
        EPD_7IN3F_PinReport();
        EPD_7IN3F_SendCommand(0x04);
        uint32_t busy = EPD_7IN3F_BusyCycle("probe power on", 1000);
        printf("probe result: %s\r\n", busy ? "PANEL ANSWERS" : "PANEL SILENT");
        if (busy) {
            EPD_7IN3F_SendCommand(0x02);
            EPD_7IN3F_SendData(0x00);
            EPD_7IN3F_BusyCycle("probe power off", 1000);
        }
    } else {
        printf("panel pins | spi | power [0|1] | probe [off_ms]\r\n");
    }
}

/******************************************************************************
function :	Clear screen
parameter:
******************************************************************************/
void EPD_7IN3F_Clear(UBYTE color)
{
    UWORD Width, Height;
    Width = (EPD_7IN3F_WIDTH % 2 == 0)? (EPD_7IN3F_WIDTH / 2 ): (EPD_7IN3F_WIDTH / 2 + 1);
    Height = EPD_7IN3F_HEIGHT;

    EPD_7IN3F_SendCommand(0x10);
    for (UWORD j = 0; j < Height; j++) {
        for (UWORD i = 0; i < Width; i++) {
			EPD_7IN3F_SendData((color<<4)|color);
        }
    }

    EPD_7IN3F_TurnOnDisplay();
}

/******************************************************************************
function :	show 7 kind of color block
parameter:
******************************************************************************/
void EPD_7IN3F_Show7Block(void)
{
    unsigned long i,j,k;
    unsigned char const Color_seven[8] =
	{EPD_7IN3F_BLACK,EPD_7IN3F_BLUE,EPD_7IN3F_GREEN,EPD_7IN3F_ORANGE,
	EPD_7IN3F_RED,EPD_7IN3F_YELLOW,EPD_7IN3F_WHITE,EPD_7IN3F_WHITE};

    EPD_7IN3F_SendCommand(0x10);
    for(i=0; i<240; i++) {
        for(k = 0 ; k < 4; k ++) {
            for(j = 0 ; j < 100; j ++) {
                EPD_7IN3F_SendData((Color_seven[k]<<4) |Color_seven[k]);
            }
        }
    }
    for(i=0; i<240; i++) {
        for(k = 4 ; k < 8; k ++) {
            for(j = 0 ; j < 100; j ++) {
                EPD_7IN3F_SendData((Color_seven[k]<<4) |Color_seven[k]);
            }
        }
    }
    EPD_7IN3F_TurnOnDisplay();
}

/******************************************************************************
function :	Sends the image buffer in RAM to e-Paper and displays
parameter:
******************************************************************************/
void EPD_7IN3F_Display(UBYTE *Image)
{
    UWORD Width, Height;
    Width = (EPD_7IN3F_WIDTH % 2 == 0)? (EPD_7IN3F_WIDTH / 2 ): (EPD_7IN3F_WIDTH / 2 + 1);
    Height = EPD_7IN3F_HEIGHT;

    EPD_7IN3F_SendCommand(0x10);
    for (UWORD j = 0; j < Height; j++) {
        for (UWORD i = 0; i < Width; i++) {
            EPD_7IN3F_SendData(Image[i + j * Width]);
        }
    }
    EPD_7IN3F_TurnOnDisplay();
}

/******************************************************************************
function :	Enter sleep mode
parameter:
******************************************************************************/
void EPD_7IN3F_Sleep(void)
{
    EPD_7IN3F_SendCommand(0x07); // DEEP_SLEEP
    EPD_7IN3F_SendData(0XA5);
}


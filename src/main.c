/*
 * Copyright (c) Vivek Yadav <zephyr.ninja23@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**********************************
| TFT           | Esp32           |
|---------------|-----------------|
| Vcc           | 5v / 3.3v       |
|---------------|-----------------|
| GND           | GND             |
|---------------|-----------------|
| CS            | D15             |
|---------------|-----------------|
| RESET         | D4              |
|---------------|-----------------|
| DC/RS         | D2              |
|---------------|-----------------|
| MOSI(6)       | D23             |
|---------------|-----------------|
| SCK           | D18             |
|---------------|-----------------|
| LED           | D32             |
|---------------|-----------------|
| MISO          |                 |
|---------------|-----------------|
| T_CLK         |                 |
|---------------|-----------------|
| T_CS          |                 |
|---------------|-----------------|
| T_DIN         |                 |
|---------------|-----------------|
| T_DO          |                 |
|---------------|-----------------|
| T_IRQ         |                 |
|---------------|-----------------|
|               |                 |
***********************************/

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree_generated.h>
#include <zephyr/sys/printk.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/display.h>
#include "watch_face_320x480_bgr888.h"
#include "digital_font_bgr888.h"
#include "text_font_bgr888.h"

/* Backlight GPIO from zephyr,user */
#define USER_NODE DT_PATH(zephyr_user)

#if DT_NODE_HAS_PROP(USER_NODE, bl_gpios)
static const struct gpio_dt_spec bl_gpio =
	GPIO_DT_SPEC_GET(USER_NODE, bl_gpios);
#endif

/* ILI9488 display node */
#define DISPLAY_NODE DT_NODELABEL(ili9488)

static void backlight_on(void)
{
#if DT_NODE_HAS_PROP(USER_NODE, bl_gpios)
	int ret;

	if (!gpio_is_ready_dt(&bl_gpio)) {
		printk("Backlight GPIO not ready\n");
		return;
	}

	ret = gpio_pin_configure_dt(&bl_gpio, GPIO_OUTPUT_ACTIVE);
	if (ret != 0) {
		printk("Backlight GPIO configure failed: %d\n", ret);
		return;
	}

	ret = gpio_pin_set_dt(&bl_gpio, 1);
	if (ret != 0) {
		printk("Backlight GPIO set failed: %d\n", ret);
		return;
	}

	printk("Backlight on (GPIO32 level=%d)\n",
	       gpio_pin_get_dt(&bl_gpio));
#endif
}

/*
 * Draw an image that lives in FLASH on demand, fastest way:
 * ONE single display_write of the whole image.
 *
 * The image array is `static const`, so the linker places it in
 * .rodata in flash (verified in zephyr.map: 0x3f40xxxx, 460800 bytes),
 * never in RAM. Zero buffer in RAM and no memcpy: the flash pointer
 * is passed directly to display_write() and the SPI driver reads the
 * bytes straight from that flash address. One write means one window
 * setup (CASET/RASET/RAMWR) instead of one per strip, so overhead is
 * minimum. (Total SPI wire time is the same 460800 bytes either way.)
 * Once drawn, nothing image-related exists in RAM.
 * Call this whenever the image is needed, from anywhere.
 */
static int draw_image_from_flash(const struct device *display_dev,
				 const unsigned char *image,
				 uint16_t width, uint16_t height,
				 uint16_t bpp)
{
	struct display_buffer_descriptor desc = {
		.buf_size = (size_t)width * height * bpp,
		.width = width,
		.height = height,
		.pitch = width,
	};

	/* Pointer directly into flash: no RAM buffer, no copy, one write. */
	int ret = display_write(display_dev, 0, 0, &desc, image);

	if (ret != 0) {
		printk("Image write failed: %d\n", ret);
		return ret;
	}

	printk("Image displayed\n");
	return 0;
}

/*
 * Draw a FLASH image on demand in strips/chunks (kept alongside the
 * fastest single-write version above).
 *
 * Same zero-RAM-buffer method (pointer directly into flash, no copy),
 * but the image is sent in chunks of `strip_height` rows:
 * e.g. strip_height=20 -> 24 writes, 40 -> 12 writes.
 * Slightly more overhead than the single-write version, but useful to
 * watch the image appear strip by strip, isolate a failing strip,
 * or compare speeds. Call whichever version is needed:
 *   draw_image_from_flash(dev, img, w, h, bpp);          // fastest
 *   draw_image_from_flash_strips(dev, img, w, h, bpp, 20); // chunked
 * Non-static so it stays available to call from anywhere.
 */
int draw_image_from_flash_strips(const struct device *display_dev,
				 const unsigned char *image,
				 uint16_t width, uint16_t height,
				 uint16_t bpp, uint16_t strip_height)
{
	if (strip_height == 0) {
		printk("Image strip height must not be 0\n");
		return -EINVAL;
	}

	size_t row_bytes = (size_t)width * bpp;

	for (uint16_t y = 0; y < height; y += strip_height) {
		uint16_t remaining = height - y;
		uint16_t strip_h = (remaining < strip_height) ?
			remaining : strip_height;

		struct display_buffer_descriptor desc = {
			.buf_size = row_bytes * strip_h,
			.width = width,
			.height = strip_h,
			.pitch = width,
		};

		/* Pointer directly into flash: no RAM buffer, no copy. */
		int ret = display_write(display_dev, 0, y, &desc,
					image + (size_t)y * row_bytes);

		if (ret != 0) {
			printk("Image strip write failed at y=%u: %d\n", y, ret);
			return ret;
		}
	}

	printk("Image displayed\n");
	return 0;
}

/*
 * Stage 2: analog watch hands over the face.
 *
 * Hands are thick lines drawn with small square "stamps" (one tiny
 * display_write per point along a Bresenham line). Stamp buffer is a
 * reusable RAM workspace of at most 9x9 pixels - the face itself is
 * never held in RAM. Colours are BGR888 byte order (B, G, R), same
 * as the face image. Stage 2 redraws the whole face from flash every
 * frame before drawing hands (simple, verifiable); stage 3 will
 * erase only the old hands by repainting face pixels under them.
 */
#define WATCH_CENTER_X 160
#define WATCH_CENTER_Y 240
#define HAND_HOUR_LEN 75
#define HAND_MINUTE_LEN 115
#define HAND_SECOND_LEN 135
#define HAND_MAX_STAMP 9

/* Draw one filled square stamp of `stamp` x `stamp` pixels at (x, y). */
static int draw_stamp(const struct device *display_dev, int16_t x, int16_t y,
		      uint16_t stamp, const uint8_t *stampbuf)
{
	struct display_buffer_descriptor desc = {
		.buf_size = (size_t)stamp * stamp * 3,
		.width = stamp,
		.height = stamp,
		.pitch = stamp,
	};

	return display_write(display_dev, x, y, &desc, (void *)stampbuf);
}

/* Draw a thick line from (x0, y0) to (x1, y1) by stamping along it. */
static int draw_thick_line(const struct device *display_dev,
			   int16_t x0, int16_t y0, int16_t x1, int16_t y1,
			   uint16_t stamp, uint8_t b, uint8_t g, uint8_t r)
{
	static uint8_t stampbuf[HAND_MAX_STAMP * HAND_MAX_STAMP * 3];

	for (size_t i = 0; i < (size_t)stamp * stamp; i++) {
		stampbuf[i * 3 + 0] = b;
		stampbuf[i * 3 + 1] = g;
		stampbuf[i * 3 + 2] = r;
	}

	int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
	int sx = (x0 < x1) ? 1 : -1;
	int dy = (y1 > y0) ? (y0 - y1) : (y1 - y0); /* negative */
	int sy = (y0 < y1) ? 1 : -1;
	int err = dx + dy;
	int x = x0;
	int y = y0;

	while (1) {
		int ret = draw_stamp(display_dev, x - stamp / 2, y - stamp / 2,
				     stamp, stampbuf);

		if (ret != 0) {
			return ret;
		}
		if (x == x1 && y == y1) {
			break;
		}
		int e2 = 2 * err;

		if (e2 >= dy) {
			err += dy;
			x += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y += sy;
		}
	}
	return 0;
}

/* Endpoint of a hand: angle is degrees clockwise from 12 o'clock. */
static void hand_endpoint(uint16_t length, float angle_deg,
			  int16_t *x, int16_t *y)
{
	const float pi = 3.14159265f;
	float a = angle_deg * pi / 180.0f;

	*x = (int16_t)(WATCH_CENTER_X + length * sinf(a) + 0.5f);
	*y = (int16_t)(WATCH_CENTER_Y - length * cosf(a) + 0.5f);
}

/*
 * Exact endpoints each hand was last drawn at. Erasing must replay
 * the identical line (same endpoint, same stamps) that was drawn -
 * recomputing the angle from the current time can differ by the
 * seconds fraction (up to ~6 degrees for the minute hand) and
 * leaves block traces of the old hand behind.
 */
static int16_t last_hour_end_x, last_hour_end_y;
static int16_t last_minute_end_x, last_minute_end_y;
static int16_t last_second_end_x, last_second_end_y;

static int draw_hour_hand(const struct device *display_dev,
			  uint32_t hour, uint32_t minute)
{
	int16_t x, y;

	hand_endpoint(HAND_HOUR_LEN,
		      ((hour % 12) + minute / 60.0f) * 30.0f, &x, &y);
	last_hour_end_x = x;
	last_hour_end_y = y;
	return draw_thick_line(display_dev, WATCH_CENTER_X, WATCH_CENTER_Y,
			       x, y, 9, 0x00, 0x00, 0x00);
}

static int draw_minute_hand(const struct device *display_dev,
			    uint32_t minute, uint32_t second)
{
	int16_t x, y;

	hand_endpoint(HAND_MINUTE_LEN,
		      (minute + second / 60.0f) * 6.0f, &x, &y);
	last_minute_end_x = x;
	last_minute_end_y = y;
	return draw_thick_line(display_dev, WATCH_CENTER_X, WATCH_CENTER_Y,
			       x, y, 6, 0x00, 0x00, 0x00);
}

static int draw_second_hand(const struct device *display_dev, uint32_t second)
{
	int16_t x, y;

	hand_endpoint(HAND_SECOND_LEN, second * 6.0f, &x, &y);
	last_second_end_x = x;
	last_second_end_y = y;
	return draw_thick_line(display_dev, WATCH_CENTER_X, WATCH_CENTER_Y,
			       x, y, 3, 0x00, 0x00, 0xFF);
}

static int draw_hub(const struct device *display_dev)
{
	static const uint8_t hubbuf[11 * 11 * 3] = {0};

	return draw_stamp(display_dev, WATCH_CENTER_X - 5,
			  WATCH_CENTER_Y - 5, 11, hubbuf);
}

/* Draw hour, minute, second hands and the center hub. */
static int draw_hands(const struct device *display_dev,
		      uint32_t hour, uint32_t minute, uint32_t second)
{
	int ret;

	ret = draw_hour_hand(display_dev, hour, minute);
	if (ret != 0) {
		return ret;
	}
	ret = draw_minute_hand(display_dev, minute, second);
	if (ret != 0) {
		return ret;
	}
	ret = draw_second_hand(display_dev, second);
	if (ret != 0) {
		return ret;
	}
	return draw_hub(display_dev);
}

/*
 * Erase a thick line by repainting the face pixels under it, stamp by
 * stamp copied row-by-row from the flash face image into a small RAM
 * stamp buffer. Used for the old second hand each tick (and for the
 * old hour/minute hands when the minute rolls over), so the hour and
 * minute hands do not need to be redrawn every second.
 */
static int erase_thick_line_from_face(const struct device *display_dev,
				      int16_t x0, int16_t y0,
				      int16_t x1, int16_t y1,
				      uint16_t stamp)
{
	static uint8_t stampbuf[HAND_MAX_STAMP * HAND_MAX_STAMP * 3];
	int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
	int sx = (x0 < x1) ? 1 : -1;
	int dy = (y1 > y0) ? (y0 - y1) : (y1 - y0); /* negative */
	int sy = (y0 < y1) ? 1 : -1;
	int err = dx + dy;
	int x = x0;
	int y = y0;

	while (1) {
		int stamp_x = x - stamp / 2;
		int stamp_y = y - stamp / 2;

		for (uint16_t row = 0; row < stamp; row++) {
			const uint8_t *src = &watch_face_bgr888[
				((size_t)(stamp_y + row) * WATCH_FACE_WIDTH +
				 stamp_x) * WATCH_FACE_BPP];
			memcpy(&stampbuf[(size_t)row * stamp * WATCH_FACE_BPP],
			       src, (size_t)stamp * WATCH_FACE_BPP);
		}

		struct display_buffer_descriptor desc = {
			.buf_size = (size_t)stamp * stamp * WATCH_FACE_BPP,
			.width = stamp,
			.height = stamp,
			.pitch = stamp,
		};
		int ret = display_write(display_dev, stamp_x, stamp_y,
					&desc, stampbuf);

		if (ret != 0) {
			return ret;
		}
		if (x == x1 && y == y1) {
			break;
		}
		int e2 = 2 * err;

		if (e2 >= dy) {
			err += dy;
			x += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y += sy;
		}
	}
	return 0;
}

/* True if two hand angles (degrees clockwise from 12) are within tol. */
static bool angles_close(float a, float b, float tol_deg)
{
	float diff = a - b;

	if (diff < 0) {
		diff = -diff;
	}
	while (diff >= 360.0f) {
		diff -= 360.0f;
	}
	if (diff > 180.0f) {
		diff = 360.0f - diff;
	}
	return diff < tol_deg;
}

/*
 * Digital hh:mm:ss readout. Glyph tiles live in flash
 * (digital_glyphs_bgr888 atlas: 0-9, colon last) and are sent
 * directly from flash - no RAM buffer. Tile background matches
 * the dark band colour (24,24,28 RGB) used by both screens.
 * On the stopwatch screen the readout is centred at y=213
 * (STOPWATCH_DIGITAL_Y).
 */
#define STOPWATCH_DIGITAL_Y 213

static int draw_digital_time(const struct device *display_dev,
			     uint32_t hour, uint32_t minute, uint32_t second,
			     int16_t y)
{
	const uint8_t idx[8] = {
		hour / 10, hour % 10, DIGITAL_GLYPH_COLON,
		minute / 10, minute % 10, DIGITAL_GLYPH_COLON,
		second / 10, second % 10,
	};
	const int16_t x_start =
		(WATCH_FACE_WIDTH - 8 * DIGITAL_GLYPH_WIDTH) / 2;

	for (int i = 0; i < 8; i++) {
		struct display_buffer_descriptor desc = {
			.buf_size = (size_t)DIGITAL_GLYPH_WIDTH *
				DIGITAL_GLYPH_HEIGHT * WATCH_FACE_BPP,
			.width = DIGITAL_GLYPH_WIDTH,
			.height = DIGITAL_GLYPH_HEIGHT,
			.pitch = DIGITAL_GLYPH_WIDTH,
		};
		const uint8_t *glyph = &digital_glyphs_bgr888[
			(size_t)idx[i] * DIGITAL_GLYPH_WIDTH *
			DIGITAL_GLYPH_HEIGHT * WATCH_FACE_BPP];
		int ret = display_write(display_dev,
					x_start + i * DIGITAL_GLYPH_WIDTH,
					y, &desc, glyph);

		if (ret != 0) {
			return ret;
		}
	}
	return 0;
}

/* Fill a rectangle with a solid BGR colour, one row at a time. */
static int fill_rect(const struct device *display_dev,
		     int16_t x, int16_t y, uint16_t w, uint16_t h,
		     uint8_t b, uint8_t g, uint8_t r)
{
	static uint8_t rowbuf[320 * 3];

	for (uint16_t i = 0; i < w; i++) {
		rowbuf[i * 3 + 0] = b;
		rowbuf[i * 3 + 1] = g;
		rowbuf[i * 3 + 2] = r;
	}

	struct display_buffer_descriptor desc = {
		.buf_size = (size_t)w * 3,
		.width = w,
		.height = 1,
		.pitch = w,
	};

	for (uint16_t row = 0; row < h; row++) {
		int ret = display_write(display_dev, x, y + row, &desc, rowbuf);

		if (ret != 0) {
			return ret;
		}
	}
	return 0;
}

/* Draw uppercase text (A-Z and space) from the flash text font. */
static int draw_text(const struct device *display_dev,
		     int16_t x, int16_t y, const char *text)
{
	for (int i = 0; text[i] != '\0'; i++) {
		uint8_t idx = (text[i] == ' ') ? TEXT_GLYPH_SPACE :
			(uint8_t)(text[i] - 'A');
		struct display_buffer_descriptor desc = {
			.buf_size = (size_t)TEXT_GLYPH_WIDTH *
				TEXT_GLYPH_HEIGHT * 3,
			.width = TEXT_GLYPH_WIDTH,
			.height = TEXT_GLYPH_HEIGHT,
			.pitch = TEXT_GLYPH_WIDTH,
		};
		const uint8_t *glyph = &text_glyphs_bgr888[
			(size_t)idx * TEXT_GLYPH_WIDTH * TEXT_GLYPH_HEIGHT * 3];
		int ret = display_write(display_dev,
					x + i * TEXT_GLYPH_WIDTH, y,
					&desc, glyph);

		if (ret != 0) {
			return ret;
		}
	}
	return 0;
}

/* Draw a button: filled rectangle (button colour) plus centred label. */
static int draw_button(const struct device *display_dev,
		       int16_t x, int16_t y, uint16_t w, uint16_t h,
		       const char *label)
{
	/* Button fill RGB (55,58,64), matching the text glyph background. */
	int ret = fill_rect(display_dev, x, y, w, h, 64, 58, 55);

	if (ret != 0) {
		return ret;
	}
	int16_t text_w = (int16_t)(strlen(label) * TEXT_GLYPH_WIDTH);

	return draw_text(display_dev, x + (w - text_w) / 2,
			 y + (h - TEXT_GLYPH_HEIGHT) / 2, label);
}

/*
 * Two separate screens: analog watch and digital stopwatch.
 * Touch switching/buttons come later (pins to be wired/confirmed);
 * for now screens auto-switch every SCREEN_SWITCH_SECONDS so both
 * can be seen. Both clocks advance every tick in the background;
 * only the visible screen is updated/drawn.
 */
enum screen_mode {
	SCREEN_ANALOG,
	SCREEN_STOPWATCH,
};

#define SCREEN_SWITCH_SECONDS 10

static int enter_analog_screen(const struct device *display_dev,
			       uint32_t hour, uint32_t minute, uint32_t second)
{
	int ret = draw_image_from_flash(display_dev, watch_face_bgr888,
					WATCH_FACE_WIDTH, WATCH_FACE_HEIGHT,
					WATCH_FACE_BPP);

	if (ret != 0) {
		return ret;
	}
	ret = draw_hands(display_dev, hour, minute, second);
	if (ret != 0) {
		return ret;
	}
	/* MODE button in the free top band (touch handled later). */
	return draw_button(display_dev, 110, 18, 100, 50, "MODE");
}

static int enter_stopwatch_screen(const struct device *display_dev,
				  uint32_t hour, uint32_t minute, uint32_t second)
{
	/* Background band colour RGB (24,24,28) = BGR (28,24,24). */
	int ret = fill_rect(display_dev, 0, 0,
			    WATCH_FACE_WIDTH, WATCH_FACE_HEIGHT,
			    28, 24, 24);

	if (ret != 0) {
		return ret;
	}
	ret = draw_button(display_dev, 110, 18, 100, 50, "MODE");
	if (ret != 0) {
		return ret;
	}
	ret = draw_digital_time(display_dev, hour, minute, second,
				STOPWATCH_DIGITAL_Y);
	if (ret != 0) {
		return ret;
	}
	/* Auto-running for now, so the left button reads STOP.
	 * Touch stage will toggle this label with run state.
	 */
	ret = draw_button(display_dev, 16, 340, 136, 64, "STOP");
	if (ret != 0) {
		return ret;
	}
	return draw_button(display_dev, 168, 340, 136, 64, "RESET");
}

int show_color(const struct device *display_dev) {
	/*
	 * Create a solid red screen.
	 * DT sets red-blue-swap, so the driver clears the panel MADCTL
	 * BGR bit and the panel follows the selected RGB_888 format:
	 * Zephyr's documented memory layout is Byte0=B, Byte1=G, Byte2=R
	 * (same order as the BGR888 image headers). Pure red is therefore:
	 * B = 0x00
	 * G = 0x00
	 * R = 0xFF
	 * (Verified by experiment: toggling red-blue-swap inverted colours.)
	 */

	/* Two pixels at a time, stored in RAM (.bss) region.
	 * Fill the screen two pixels at a time, left to right,
	 * top to bottom, with a 50 ms gap after every write.
	 * Note: (320 * 480 / 2) * 50 ms is about 1.07 hours for
	 * the full screen.
	 */
	static uint8_t pixelbuf[2 * 3];
	int ret = 0;

	/* Pixel 1 */
	pixelbuf[0] = 0x00; /* B */
	pixelbuf[1] = 0x00; /* G */
	pixelbuf[2] = 0xFF; /* R */
	/* Pixel 2 */
	pixelbuf[3] = 0x00; /* B */
	pixelbuf[4] = 0x00; /* G */
	pixelbuf[5] = 0xFF; /* R */

	struct display_buffer_descriptor desc = {
		.buf_size = sizeof(pixelbuf),
		.width = 2,
		.height = 1,
		.pitch = 2,
	};

	for (uint16_t y = 0; y < 480; y++) {
		for (uint16_t x = 0; x < 320; x += 2) {
			ret = display_write(display_dev, x, y,
					&desc, pixelbuf);
			if (ret != 0) {
				printk("Red 2-pixel write failed at x=%u y=%u: %d\n",
						x, y, ret);
				goto red_done;
			}
			k_msleep(50);
		}
	}

	printk("Red screen displayed\n");

red_done:

	k_sleep(K_SECONDS(3));
	return ret;
}

int main(void)
{
	const struct device *display_dev;
	struct display_capabilities caps;
	int ret;

	printk("ILI9488 demo start\n");

	/* Backlight first: independent of display init, and its log line
	 * proves GPIO32 is actually being driven.
	 */
	backlight_on();

	display_dev = DEVICE_DT_GET(DISPLAY_NODE);

	if (!device_is_ready(display_dev)) {
		printk("Display device not ready\n");
		return -ENODEV;
	}

	display_get_capabilities(display_dev, &caps);

	printk("Resolution: %ux%u\n",
	       caps.x_resolution,
	       caps.y_resolution);
	printk("Pixel Format: %u\n", caps.current_pixel_format);

	ret = display_blanking_off(display_dev);
	if (ret != 0) {
		printk("Display blanking off failed: %d\n", ret);
	}

	/*
	 * Two-screen watch loop, ticking once per second:
	 *  - Analog screen: software wall clock from 10:10:30.
	 *    Face/hour/minute drawn once per entry; each tick only
	 *    the second hand is erased (face stamps from flash) and
	 *    redrawn. Hour/minute redrawn only at minute rollover
	 *    or if the erased second hand overlapped them.
	 *  - Stopwatch screen: digital elapsed hh:mm:ss counting up
	 *    from 00:00:00 (auto-running until touch arrives).
	 * Both clocks advance every tick in the background; only the
	 * visible screen is updated. Screens auto-switch every
	 * SCREEN_SWITCH_SECONDS until touch MODE buttons are wired.
	 * Sleep is shortened by drawing time for 1.00 s intervals.
	 */
	uint32_t hour = 10, minute = 10, second = 30;
	uint32_t sw_hour = 0, sw_minute = 0, sw_second = 0;
	enum screen_mode screen = SCREEN_ANALOG;
	uint32_t ticks_on_screen = 0;

	ret = enter_analog_screen(display_dev, hour, minute, second);
	if (ret != 0) {
		printk("Analog screen enter failed: %d\n", ret);
	}

	printk("Analog %02u:%02u:%02u | Stopwatch %02u:%02u:%02u | Screen: Analog\n",
	       hour, minute, second, sw_hour, sw_minute, sw_second);

	while (1) {
		int64_t tick_start = k_uptime_get();
		uint32_t old_hour = hour, old_minute = minute, old_second = second;
		bool minute_changed = false;
		bool screen_just_entered = false;

		/* Advance the software clock by one second. */
		if (++second >= 60) {
			second = 0;
			minute_changed = true;
			if (++minute >= 60) {
				minute = 0;
				if (++hour >= 24) {
					hour = 0;
				}
			}
		}

		/* Advance the stopwatch elapsed time by one second. */
		if (++sw_second >= 60) {
			sw_second = 0;
			if (++sw_minute >= 60) {
				sw_minute = 0;
				if (++sw_hour >= 24) {
					sw_hour = 0;
				}
			}
		}

		/* Temporary demo switching until touch MODE arrives:
		 * toggle screens every SCREEN_SWITCH_SECONDS. On entry
		 * the full screen is drawn, so no partial update below.
		 */
		if (++ticks_on_screen >= SCREEN_SWITCH_SECONDS) {
			ticks_on_screen = 0;
			screen_just_entered = true;
			screen = (screen == SCREEN_ANALOG) ?
				SCREEN_STOPWATCH : SCREEN_ANALOG;
			if (screen == SCREEN_ANALOG) {
				ret = enter_analog_screen(display_dev, hour,
							  minute, second);
			} else {
				ret = enter_stopwatch_screen(display_dev, sw_hour,
							     sw_minute, sw_second);
			}
			if (ret != 0) {
				printk("Screen enter failed: %d\n", ret);
			}
		}

		if (screen_just_entered) {
			/* Full screen already drawn by enter_* above. */
		} else if (screen == SCREEN_ANALOG && minute_changed) {
			/* Erase all old hands at their last drawn endpoints
			 * (exact lines that were drawn), then draw new time.
			 */
			ret = erase_thick_line_from_face(display_dev,
							 WATCH_CENTER_X, WATCH_CENTER_Y,
							 last_hour_end_x, last_hour_end_y, 9);
			if (ret == 0) {
				ret = erase_thick_line_from_face(display_dev,
								 WATCH_CENTER_X, WATCH_CENTER_Y,
								 last_minute_end_x,
								 last_minute_end_y, 6);
			}
			if (ret == 0) {
				ret = erase_thick_line_from_face(display_dev,
								 WATCH_CENTER_X, WATCH_CENTER_Y,
								 last_second_end_x,
								 last_second_end_y, 3);
			}
			if (ret == 0) {
				ret = draw_hands(display_dev, hour, minute, second);
			}
		} else if (screen == SCREEN_ANALOG) {
			/* Erase only the old second hand, draw the new one. */
			ret = erase_thick_line_from_face(display_dev,
							 WATCH_CENTER_X, WATCH_CENTER_Y,
							 last_second_end_x,
							 last_second_end_y, 3);
			if (ret == 0) {
				float old_sec_angle = old_second * 6.0f;
				float hour_angle =
					((old_hour % 12) + old_minute / 60.0f) * 30.0f;
				float min_angle =
					(old_minute + old_second / 60.0f) * 6.0f;

				/* Repair hour/minute if the erased second
				 * hand was lying on top of them. Redraw to
				 * their stored endpoints (the exact lines
				 * originally drawn), not recomputed angles.
				 */
				if (angles_close(old_sec_angle, hour_angle, 3.0f)) {
					ret = draw_thick_line(display_dev,
							      WATCH_CENTER_X, WATCH_CENTER_Y,
							      last_hour_end_x,
							      last_hour_end_y,
							      9, 0x00, 0x00, 0x00);
				}
				if (ret == 0 &&
				    angles_close(old_sec_angle, min_angle, 3.0f)) {
					ret = draw_thick_line(display_dev,
							      WATCH_CENTER_X, WATCH_CENTER_Y,
							      last_minute_end_x,
							      last_minute_end_y,
							      6, 0x00, 0x00, 0x00);
				}
			}
			if (ret == 0) {
				ret = draw_second_hand(display_dev, second);
			}
			if (ret == 0) {
				ret = draw_hub(display_dev);
			}
		} else {
			/* Stopwatch screen: redraw digital elapsed only. */
			ret = draw_digital_time(display_dev, sw_hour, sw_minute,
						sw_second, STOPWATCH_DIGITAL_Y);
		}

		if (ret != 0) {
			printk("Display update failed: %d\n", ret);
		}

		printk("Analog %02u:%02u:%02u | Stopwatch %02u:%02u:%02u | Screen: %s\n",
		       hour, minute, second, sw_hour, sw_minute, sw_second,
		       (screen == SCREEN_ANALOG) ? "Analog" : "Stopwatch");

		int64_t elapsed = k_uptime_get() - tick_start;

		if (elapsed < 1000) {
			k_msleep(1000 - elapsed);
		}
	}

	return 0;
}

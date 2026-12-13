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
| MISO          | D19             |
|---------------|-----------------|
| T_CLK         | D18             |
|---------------|-----------------|
| T_CS          | D5              |
|---------------|-----------------|
| T_DIN         | D23             |
|---------------|-----------------|
| T_DO          | D19             |
|---------------|-----------------|
| T_IRQ         | D27             |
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

/*
 * Touch controller (XPT2046) compile-time switch.
 * 0 = touch code compiled out (normal watch build).
 * 1 = touch enabled (also requires CONFIG_INPUT_XPT2046=y in
 *     prj.conf; DT node is present in app.overlay).
 * Touch position data path has a hardware wiring issue (all-zero
 * reads), so this stays 0 until the wiring is fixed.
 */
#define WATCH_ENABLE_TOUCH 0

#if WATCH_ENABLE_TOUCH
#include <zephyr/input/input.h>
#endif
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
 * Both clocks advance every tick in the background; only the
 * selected screen is updated/drawn. Touch switching/buttons
 * come later - for now the boot screen is chosen at compile
 * time with WATCH_START_WITH_ANALOG_SCREEN (1 = analog screen,
 * 0 = stopwatch screen; change the value and recompile).
 */
enum screen_mode {
	SCREEN_ANALOG,
	SCREEN_STOPWATCH,
};

#define WATCH_START_WITH_ANALOG_SCREEN 1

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

#if WATCH_ENABLE_TOUCH
/*
 * Touch input (XPT2046 on SPI3, CS=D5, IRQ=D27 - see app.overlay
 * and the wiring table at the top of this file).
 *
 * Phase 1 (diagnostic): the callback only stores the latest
 * reported position/pressed state; the main loop draws a red
 * marker at the reported coordinates and prints them. Tap the
 * four corners to calibrate axis inversion/swap before buttons
 * are trusted. Drawing is kept in the main loop so display
 * writes never race between threads.
 */
static volatile int16_t touch_x, touch_y;
static volatile bool touch_pressed;
/* Latched on press/release so even a quick tap shorter than one
 * main-loop tick is not missed by the polling consumption below.
 */
static volatile int16_t touch_press_x, touch_press_y;
static volatile int16_t touch_release_x, touch_release_y;
static volatile bool touch_press_pending, touch_release_pending;

static void touch_callback(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);

	if (evt->type == INPUT_EV_ABS && evt->code == INPUT_ABS_X) {
		touch_x = (int16_t)evt->value;
	} else if (evt->type == INPUT_EV_ABS && evt->code == INPUT_ABS_Y) {
		touch_y = (int16_t)evt->value;
	} else if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_TOUCH) {
		touch_pressed = evt->value != 0;
		if (touch_pressed) {
			touch_press_x = touch_x;
			touch_press_y = touch_y;
			touch_press_pending = true;
		} else {
			touch_release_x = touch_x;
			touch_release_y = touch_y;
			touch_release_pending = true;
		}
	}
}

INPUT_CALLBACK_DEFINE(NULL, touch_callback, NULL);

/* Draw a red 11x11 marker at reported touch coordinates (clamped). */
static int draw_touch_marker(const struct device *display_dev,
			     int16_t x, int16_t y)
{
	static uint8_t markerbuf[11 * 11 * 3];
	int16_t mx = x - 5;
	int16_t my = y - 5;

	if (mx < 0) {
		mx = 0;
	}
	if (my < 0) {
		my = 0;
	}
	if (mx > WATCH_FACE_WIDTH - 11) {
		mx = WATCH_FACE_WIDTH - 11;
	}
	if (my > WATCH_FACE_HEIGHT - 11) {
		my = WATCH_FACE_HEIGHT - 11;
	}

	for (size_t i = 0; i < 11 * 11; i++) {
		markerbuf[i * 3 + 0] = 0x00; /* B */
		markerbuf[i * 3 + 1] = 0x00; /* G */
		markerbuf[i * 3 + 2] = 0xFF; /* R */
	}
	return draw_stamp(display_dev, mx, my, 11, markerbuf);
}

/*
 * Touch calibration (on-screen wizard, run at boot).
 *
 * Shows a crosshair at 5 known targets (4 corners + centre), one
 * at a time. Each tap's reported coordinates are recorded, then
 * the axis mapping is derived: swapped axes (reported x follows
 * target y or vice versa), per-axis scale/offset (negative scale
 * = inverted axis, absorbed into the affine). The mapping is
 * applied to every later touch report in touch_apply_calibration().
 * Values are RAM-only for now; once known they can be baked into
 * the DT (inverted-x/y, swapped-x-y, min/max) and this wizard
 * skipped. A 30 s timeout per point aborts to identity mapping
 * so the watch still boots without touch.
 */
static bool touch_swapped;
static float touch_x_scale = 1.0f, touch_x_offset = 0.0f;
static float touch_y_scale = 1.0f, touch_y_offset = 0.0f;

static void touch_apply_calibration(int16_t rx, int16_t ry,
				    int16_t *cx, int16_t *cy)
{
	float ux = touch_swapped ? (float)ry : (float)rx;
	float uy = touch_swapped ? (float)rx : (float)ry;
	float fx = ux * touch_x_scale + touch_x_offset;
	float fy = uy * touch_y_scale + touch_y_offset;

	if (fx < 0.0f) {
		fx = 0.0f;
	} else if (fx > WATCH_FACE_WIDTH - 1) {
		fx = WATCH_FACE_WIDTH - 1;
	}
	if (fy < 0.0f) {
		fy = 0.0f;
	} else if (fy > WATCH_FACE_HEIGHT - 1) {
		fy = WATCH_FACE_HEIGHT - 1;
	}
	*cx = (int16_t)(fx + 0.5f);
	*cy = (int16_t)(fy + 0.5f);
}

static int touch_abs_int(int v)
{
	return (v < 0) ? -v : v;
}

static int run_touch_calibration(const struct device *display_dev,
				 const struct device *touch_dev)
{
	static const int16_t targets[5][2] = {
		{40, 40}, {280, 40}, {40, 440}, {280, 440}, {160, 240},
	};
	int16_t reported[5][2];
	int ret;

	if (!device_is_ready(touch_dev)) {
		printk("Calibration skipped: touch not ready\n");
		return -ENODEV;
	}

	/* Background RGB (24,24,28) = BGR (28,24,24), like stopwatch screen. */
	ret = fill_rect(display_dev, 0, 0, WATCH_FACE_WIDTH, WATCH_FACE_HEIGHT,
			28, 24, 24);
	if (ret != 0) {
		return ret;
	}
	ret = draw_text(display_dev, 7, 24, "TOUCH CALIBRATION");
	if (ret != 0) {
		return ret;
	}
	ret = draw_text(display_dev, 25, 52, "TAP THE MARKER");
	if (ret != 0) {
		return ret;
	}

	for (int step = 0; step < 5; step++) {
		int16_t tx = targets[step][0];
		int16_t ty = targets[step][1];

		if (step > 0) {
			ret = fill_rect(display_dev,
					targets[step - 1][0] - 28,
					targets[step - 1][1] - 28, 56, 56,
					28, 24, 24);
			if (ret != 0) {
				return ret;
			}
		}

		/* Red crosshair (BGR red = 0,0,255) and step digit. */
		ret = fill_rect(display_dev, tx - 24, ty - 3, 48, 6, 0, 0, 0xFF);
		if (ret != 0) {
			return ret;
		}
		ret = fill_rect(display_dev, tx - 3, ty - 24, 6, 48, 0, 0, 0xFF);
		if (ret != 0) {
			return ret;
		}
		{
			struct display_buffer_descriptor desc = {
				.buf_size = (size_t)DIGITAL_GLYPH_WIDTH *
					DIGITAL_GLYPH_HEIGHT * 3,
				.width = DIGITAL_GLYPH_WIDTH,
				.height = DIGITAL_GLYPH_HEIGHT,
				.pitch = DIGITAL_GLYPH_WIDTH,
			};
			const uint8_t *glyph = &digital_glyphs_bgr888[
				(size_t)(step + 1) * DIGITAL_GLYPH_WIDTH *
				DIGITAL_GLYPH_HEIGHT * 3];

			ret = display_write(display_dev, 16, 16, &desc, glyph);
			if (ret != 0) {
				return ret;
			}
		}

		printk("Calibration point %d: tap target (%d,%d)\n",
		       step + 1, tx, ty);

		/* Wait for a latched press (30 s timeout per point). */
		int64_t start = k_uptime_get();
		bool got = false;
		int16_t rx = 0, ry = 0;

		while ((k_uptime_get() - start) < 30000) {
			unsigned int key = irq_lock();

			if (touch_press_pending) {
				touch_press_pending = false;
				rx = touch_press_x;
				ry = touch_press_y;
				got = true;
			}
			irq_unlock(key);
			if (got) {
				break;
			}
			k_msleep(50);
		}
		if (!got) {
			printk("Calibration timeout at point %d\n", step + 1);
			return -ETIMEDOUT;
		}
		reported[step][0] = rx;
		reported[step][1] = ry;
		printk("Calibration point %d: reported x=%d y=%d\n",
		       step + 1, rx, ry);
	}

	/* Derive swapped axes from TL->TR and TL->BL reported deltas. */
	int dx1 = reported[1][0] - reported[0][0];
	int dy1 = reported[1][1] - reported[0][1];
	int dx2 = reported[2][0] - reported[0][0];
	int dy2 = reported[2][1] - reported[0][1];

	bool swapped = (touch_abs_int(dx1) < touch_abs_int(dy1)) ||
		       (touch_abs_int(dy2) < touch_abs_int(dx2));

	float ux[5], uy[5];

	for (int i = 0; i < 5; i++) {
		ux[i] = swapped ? (float)reported[i][1] : (float)reported[i][0];
		uy[i] = swapped ? (float)reported[i][0] : (float)reported[i][1];
	}

	float denom_x = ux[1] - ux[0];
	float denom_y = uy[2] - uy[0];

	/* Reject invalid data (e.g. all-zero SPI reads when the touch
	 * controller does not respond): keep the identity mapping
	 * instead of applying a bogus calibration.
	 */
	if (denom_x == 0.0f || denom_y == 0.0f) {
		printk("Calibration invalid: no axis movement in reported "
		       "data (check T_CS/T_DO wiring)\n");
		return -EINVAL;
	}

	touch_swapped = swapped;
	touch_x_scale = 240.0f / denom_x;
	touch_x_offset = 40.0f - ux[0] * touch_x_scale;
	touch_y_scale = 400.0f / denom_y;
	touch_y_offset = 40.0f - uy[0] * touch_y_scale;

	printk("Calibration done: swapped=%d x_scale=%d.%03d x_off=%d.%03d "
	       "y_scale=%d.%03d y_off=%d.%03d\n",
	       touch_swapped,
	       (int)touch_x_scale, (int)(touch_x_scale * 1000) % 1000,
	       (int)touch_x_offset, (int)(touch_x_offset * 1000) % 1000,
	       (int)touch_y_scale, (int)(touch_y_scale * 1000) % 1000,
	       (int)touch_y_offset, (int)(touch_y_offset * 1000) % 1000);

	ret = fill_rect(display_dev, 0, 0, WATCH_FACE_WIDTH, WATCH_FACE_HEIGHT,
			28, 24, 24);
	if (ret != 0) {
		return ret;
	}
	ret = draw_text(display_dev, 16, 228, "CALIBRATION DONE");
	if (ret != 0) {
		return ret;
	}
	k_sleep(K_SECONDS(2));
	return 0;
}

/*
 * TEMPORARY bit-bang diagnostic (set to 0 to disable when done).
 * Bypasses the SPI peripheral entirely: drives CS/SCK/MOSI as plain
 * GPIOs and reads MISO directly, printing raw XPT2046 response bytes.
 * This isolates wiring/power from Zephyr SPI/CS/pinctrl configuration.
 * NOTE: while enabled it steals the SPI pins, so the TFT will not
 * work in this build - that is expected for the diagnostic run.
 */
#define TOUCH_BITBANG_DIAGNOSTIC 0

#if TOUCH_BITBANG_DIAGNOSTIC
#define BB_SCK 18
#define BB_MOSI 23
#define BB_MISO 19
#define BB_CS 5
#define BB_IRQ 27

static const struct device *bb_gpio0;

static uint8_t bb_transfer_byte_phase(uint8_t out, bool sample_after_rise)
{
	uint8_t in = 0;

	for (int i = 7; i >= 0; i--) {
		gpio_pin_set_raw(bb_gpio0, BB_MOSI, (out >> i) & 1);
		k_busy_wait(2);
		if (!sample_after_rise) {
			in = (in << 1) |
				(uint8_t)gpio_pin_get_raw(bb_gpio0, BB_MISO);
		}
		gpio_pin_set_raw(bb_gpio0, BB_SCK, 1);
		k_busy_wait(2);
		if (sample_after_rise) {
			in = (in << 1) |
				(uint8_t)gpio_pin_get_raw(bb_gpio0, BB_MISO);
		}
		gpio_pin_set_raw(bb_gpio0, BB_SCK, 0);
		k_busy_wait(2);
	}
	return in;
}

/* One 9-byte pipelined transfer, byte-identical to the Zephyr
 * xpt2046 driver pattern (Z1, Z2, X, Y commands interleaved with
 * conversion results). Differential mode (SER=0): 0xB3/0xC3/0xD3
 * power-on, 0x90 Y power-off.
 */
static void bb_transfer9(bool sample_after_rise, uint8_t rx[9])
{
	static const uint8_t tx[9] = {
		0xB3, 0x00, 0xC3, 0x00, 0xD3, 0x00, 0x90, 0x00, 0x00,
	};

	gpio_pin_set_raw(bb_gpio0, BB_CS, 0);
	k_busy_wait(2);
	for (int j = 0; j < 9; j++) {
		rx[j] = bb_transfer_byte_phase(tx[j], sample_after_rise);
	}
	gpio_pin_set_raw(bb_gpio0, BB_CS, 1);
	k_busy_wait(2);
}

static uint16_t bb_convert(const uint8_t *buf, int idx)
{
	return (uint16_t)(((buf[idx] & 0x7f) << 5) | (buf[idx + 1] >> 3));
}

static int touch_bitbang_diagnostic_loop(void)
{
	bb_gpio0 = DEVICE_DT_GET(DT_NODELABEL(gpio0));

	gpio_pin_configure(bb_gpio0, BB_SCK, GPIO_OUTPUT_LOW);
	gpio_pin_configure(bb_gpio0, BB_MOSI, GPIO_OUTPUT_LOW);
	gpio_pin_configure(bb_gpio0, BB_CS, GPIO_OUTPUT_HIGH);
	gpio_pin_configure(bb_gpio0, BB_MISO, GPIO_INPUT);
	gpio_pin_configure(bb_gpio0, BB_IRQ, GPIO_INPUT);
	/* Silence the Zephyr xpt2046 driver interrupt during bit-bang:
	 * PENIRQ toggles during our measurement cycles and otherwise
	 * floods the input queue with dropped-event warnings. The pin
	 * level itself is still readable via gpio_pin_get_raw().
	 */
	gpio_pin_interrupt_configure(bb_gpio0, BB_IRQ, GPIO_INT_DISABLE);

	printk("BITBANG2 DIAGNOSTIC: prints ONLY while touching, once per position change.\n");
	printk("Hold finger at a corner for ~2 s, then release. Repeat for other corners.\n");
	printk("BB1 = sample after rising edge (mode 1), BB0 = sample before rising (mode 0, datasheet).\n");

	int last_x = -1000, last_y = -1000;

	while (1) {
		uint8_t rx1[9], rx0[9];
		int irq;

		bb_transfer9(true, rx1);
		bb_transfer9(false, rx0);
		irq = gpio_pin_get_raw(bb_gpio0, BB_IRQ);

		/* Print only while touching (irq low) and only when the
		 * decoded BB0 position has moved - keeps serial output
		 * to a few lines per tap, easy to copy/paste.
		 */
		if (irq == 0) {
			int x0 = bb_convert(rx0, 5);
			int y0 = bb_convert(rx0, 7);
			int dx = x0 - last_x;
			int dy = y0 - last_y;

			if (dx < 0) {
				dx = -dx;
			}
			if (dy < 0) {
				dy = -dy;
			}
			if (dx > 8 || dy > 8) {
				printk("BB1 rx=%02x%02x%02x%02x%02x%02x%02x%02x%02x "
				       "x=%u y=%u z=%u\n",
				       rx1[0], rx1[1], rx1[2], rx1[3], rx1[4],
				       rx1[5], rx1[6], rx1[7], rx1[8],
				       bb_convert(rx1, 5), bb_convert(rx1, 7),
				       bb_convert(rx1, 1) + 4096 - bb_convert(rx1, 3));
				printk("BB0 rx=%02x%02x%02x%02x%02x%02x%02x%02x%02x "
				       "x=%u y=%u z=%u\n",
				       rx0[0], rx0[1], rx0[2], rx0[3], rx0[4],
				       rx0[5], rx0[6], rx0[7], rx0[8],
				       x0, y0,
				       bb_convert(rx0, 1) + 4096 - bb_convert(rx0, 3));
				last_x = x0;
				last_y = y0;
			}
		}
		k_msleep(250);
	}
	return 0;
}
#endif /* TOUCH_BITBANG_DIAGNOSTIC */
#endif /* WATCH_ENABLE_TOUCH */

int main(void)
{
	const struct device *display_dev;
#if WATCH_ENABLE_TOUCH
	const struct device *touch_dev;
#endif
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

#if WATCH_ENABLE_TOUCH
	touch_dev = DEVICE_DT_GET(DT_NODELABEL(xpt2046));

	if (!device_is_ready(touch_dev)) {
		printk("Touch device not ready (watch continues without touch)\n");
	} else {
		printk("Touch device ready\n");
	}

#if TOUCH_BITBANG_DIAGNOSTIC
	printk("*** BITBANG DIAGNOSTIC BUILD: TFT disabled, raw touch reads only ***\n");
	(void)touch_bitbang_diagnostic_loop(); /* never returns */
#endif
#endif /* WATCH_ENABLE_TOUCH */

	display_get_capabilities(display_dev, &caps);

	printk("Resolution: %ux%u\n",
	       caps.x_resolution,
	       caps.y_resolution);
	printk("Pixel Format: %u\n", caps.current_pixel_format);

	ret = display_blanking_off(display_dev);
	if (ret != 0) {
		printk("Display blanking off failed: %d\n", ret);
	}

#if WATCH_ENABLE_TOUCH
	/* On-screen touch calibration wizard (5 tapped crosshairs).
	 * On timeout/failure the identity mapping is kept and the
	 * watch still boots. Results are printed for later baking
	 * into DT properties.
	 */
	ret = run_touch_calibration(display_dev, touch_dev);
	if (ret != 0) {
		printk("Touch calibration not completed: %d (continuing)\n", ret);
	}
#endif /* WATCH_ENABLE_TOUCH */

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
	 * selected screen is updated. The boot screen is chosen at
	 * compile time (WATCH_START_WITH_ANALOG_SCREEN); there is no
	 * auto-switch. Touch MODE will switch at runtime later.
	 * Sleep is shortened by drawing time for 1.00 s intervals.
	 */
	uint32_t hour = 10, minute = 10, second = 30;
	uint32_t sw_hour = 0, sw_minute = 0, sw_second = 0;
	enum screen_mode screen = WATCH_START_WITH_ANALOG_SCREEN ?
		SCREEN_ANALOG : SCREEN_STOPWATCH;

	ret = (screen == SCREEN_ANALOG) ?
		enter_analog_screen(display_dev, hour, minute, second) :
		enter_stopwatch_screen(display_dev, sw_hour, sw_minute, sw_second);
	if (ret != 0) {
		printk("Initial screen enter failed: %d\n", ret);
	}

	printk("Analog %02u:%02u:%02u | Stopwatch %02u:%02u:%02u | Screen: %s\n",
	       hour, minute, second, sw_hour, sw_minute, sw_second,
	       (screen == SCREEN_ANALOG) ? "Analog" : "Stopwatch");

	while (1) {
		int64_t tick_start = k_uptime_get();
		uint32_t old_hour = hour, old_minute = minute, old_second = second;
		bool minute_changed = false;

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

		if (screen == SCREEN_ANALOG && minute_changed) {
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

#if WATCH_ENABLE_TOUCH
		/* Touch diagnostic (phase 1): draw marker at the reported
		 * position and print latched press/release events. Tap
		 * corners to calibrate axes. Latch copy/clear is atomic
		 * w.r.t. the input-thread callback.
		 */
		{
			unsigned int key = irq_lock();
			bool has_press = touch_press_pending;
			bool has_release = touch_release_pending;
			int16_t px = touch_press_x, py = touch_press_y;
			int16_t rx = touch_release_x, ry = touch_release_y;

			touch_press_pending = false;
			touch_release_pending = false;
			irq_unlock(key);

			if (has_press) {
				int16_t cx, cy;
				int mret;

				touch_apply_calibration(px, py, &cx, &cy);
				mret = draw_touch_marker(display_dev, cx, cy);
				printk("Touch pressed: reported x=%d y=%d "
				       "calibrated x=%d y=%d (marker ret %d)\n",
				       px, py, cx, cy, mret);
			}
			if (has_release) {
				int16_t cx, cy;

				touch_apply_calibration(rx, ry, &cx, &cy);
				printk("Touch released: reported x=%d y=%d "
				       "calibrated x=%d y=%d\n", rx, ry, cx, cy);
			}
		}
#endif /* WATCH_ENABLE_TOUCH */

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

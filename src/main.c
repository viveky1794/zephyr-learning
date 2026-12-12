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
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree_generated.h>
#include <zephyr/sys/printk.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/display.h>
#include "watch_face_320x480_bgr888.h"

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

	/* Watch face is in flash (.rodata); draw it once in one write.
	 * It stays in the panel's memory; hands will be drawn over it.
	 */
	ret = draw_image_from_flash(display_dev, watch_face_bgr888,
				    WATCH_FACE_WIDTH, WATCH_FACE_HEIGHT,
				    WATCH_FACE_BPP);
	if (ret != 0) {
		printk("Image write failed: %d\n", ret);
	}

	while (1) {
		k_sleep(K_SECONDS(1));
	}

	return 0;
}

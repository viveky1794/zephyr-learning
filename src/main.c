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
#include "image_320x480_bgr888_from_landscape.h"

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

     /*framebuf is store into RAM (.bss) region */
	static uint8_t framebuf[320 * 20 * 3];

	for (size_t i = 0; i < sizeof(framebuf); i += 3) {
		framebuf[i + 0] = 0x00; /* B */
		framebuf[i + 1] = 0x00; /* G */
		framebuf[i + 2] = 0xFF; /* R */
	}
   
	struct display_buffer_descriptor desc = {
		.buf_size = sizeof(framebuf),
		.width = 320,
		.height = 20,
		.pitch = 320,
	};
    
	for (uint16_t y = 0; y < 480; y += 20) {
		ret = display_write(display_dev, 0, y,
				    &desc, framebuf);
		if (ret != 0) {
			printk("Red strip write failed at y=%u: %d\n",
			       y, ret);
			break;
		}
	}

	printk("Red screen displayed\n");
    
    k_sleep(K_SECONDS(3));

	struct display_buffer_descriptor desc_image = {
		.buf_size = sizeof(image_bgr888),
		.width    = IMAGE_WIDTH,
		.height   = IMAGE_HEIGHT,
		.pitch    = IMAGE_WIDTH,
	};

	ret = display_write(display_dev, 0, 0, &desc_image, image_bgr888);
	if (ret != 0) {
		printk("Image write failed: %d\n", ret);
	} else {
		printk("Image displayed\n");
	}

	while (1) {
		k_sleep(K_SECONDS(1));
	}

	return 0;
}

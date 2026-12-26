#pragma once

#include <stdint.h>
#include <stddef.h>

// ============================================================================
// Waveshare ESP32-S3-Touch-LCD-4.3 (N16R8: 16MB Flash + 8MB OPI PSRAM)
// Verified hardware pinout & ST7262 800x480 RGB565 timing
// ============================================================================

#define LCD_H_RES              800
#define LCD_V_RES              480
#define LCD_FRAME_PIXELS       (LCD_H_RES * LCD_V_RES)
#define LCD_FRAME_BYTES        (LCD_FRAME_PIXELS * sizeof(uint16_t)) // 768,000 bytes

// Stable RGB timing for ST7262 + OPI PSRAM (14 MHz -> ~34 Hz VSYNC, zero underrun)
#define LCD_PCLK_HZ            (14 * 1000 * 1000)
#define LCD_HSYNC_PULSE_WIDTH  4
#define LCD_HSYNC_BACK_PORCH   8
#define LCD_HSYNC_FRONT_PORCH  8
#define LCD_VSYNC_PULSE_WIDTH  4
#define LCD_VSYNC_BACK_PORCH   8
#define LCD_VSYNC_FRONT_PORCH  8
#define LCD_BOUNCE_BUFFER_PX   (LCD_H_RES * 10)

// RGB Control Pins
#define PIN_LCD_HSYNC          46
#define PIN_LCD_VSYNC          3
#define PIN_LCD_DE             5
#define PIN_LCD_PCLK           7
#define PIN_LCD_DISP           (-1)

// RGB565 16-bit Data Pins (B0..B4, G0..G5, R0..R4)
#define PIN_LCD_DATA0          14 // B0
#define PIN_LCD_DATA1          38 // B1
#define PIN_LCD_DATA2          18 // B2
#define PIN_LCD_DATA3          17 // B3
#define PIN_LCD_DATA4          10 // B4
#define PIN_LCD_DATA5          39 // G0
#define PIN_LCD_DATA6          0  // G1
#define PIN_LCD_DATA7          45 // G2
#define PIN_LCD_DATA8          48 // G3
#define PIN_LCD_DATA9          47 // G4
#define PIN_LCD_DATA10         21 // G5
#define PIN_LCD_DATA11         1  // R0
#define PIN_LCD_DATA12         2  // R1
#define PIN_LCD_DATA13         42 // R2
#define PIN_LCD_DATA14         41 // R3
#define PIN_LCD_DATA15         40 // R4

// Shared I2C Bus (CH422G + GT911)
#define PIN_I2C_SDA            8
#define PIN_I2C_SCL            9
#define I2C_MASTER_FREQ_HZ     400000

// GT911 Capacitive Touch
#define PIN_TOUCH_INT          4
#define GT911_ADDR_PRIMARY     0x5D
#define GT911_ADDR_SECONDARY   0x14

// CH422G I2C IO Expander
#define CH422G_ADDR_WR_SET     0x24
#define CH422G_ADDR_WR_IO      0x38
#define CH422G_BIT_TP_RST      (1u << 1)
#define CH422G_BIT_LCD_BL      (1u << 2)
#define CH422G_BIT_LCD_RST     (1u << 3)
#define CH422G_BIT_SD_CS       (1u << 4)
#define CH422G_BIT_USB_SEL     (1u << 5) // MUST remain 0 for USB-Serial/JTAG!

/*
 * lcd_st7789.c — ESP-IDF esp_lcd + 全屏帧缓冲（PSRAM）
 *
 * 240x284 RGB565 = 136,320 字节，放 PSRAM 无压力；每帧整屏刷一次。
 * 配置对齐官方 BSP waveshare/esp32_s3_touch_lcd_1_83 v2.0.0 的 bsp_display_new()：
 *   SPI 24MHz / mode 0 / RGB / 16bpp / invert_color(true) / gap 0。
 * 文档：https://docs.waveshare.net/ESP32-S3-Touch-LCD-1.83/
 */
#include "lcd_st7789.h"
#include "board.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "lcd";

static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_fb;

#define BL_LEDC_CH   LEDC_CHANNEL_0
#define BL_LEDC_TMR  LEDC_TIMER_0

void lcd_backlight(uint8_t percent)
{
    if (percent > 100) percent = 100;
    /* LEDC 10bit，0..1023 */
    uint32_t duty = (uint32_t)percent * 1023 / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CH, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_LEDC_CH);
}

bool lcd_init(void)
{
    /* ---- 背光 PWM ---- */
    ledc_timer_config_t tcfg = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num       = BL_LEDC_TMR,
        .freq_hz         = 5000,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&tcfg);

    ledc_channel_config_t ccfg = {
        .gpio_num   = PIN_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = BL_LEDC_CH,
        .timer_sel  = BL_LEDC_TMR,
        .duty       = 0,
        .hpoint     = 0,
    };
    ledc_channel_config(&ccfg);
    lcd_backlight(100);

    /* ---- SPI ---- */
    spi_bus_config_t buscfg = {
        .mosi_io_num     = PIN_LCD_MOSI,
        .miso_io_num     = -1,
        .sclk_io_num     = PIN_LCD_SCLK,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = LCD_W * LCD_H * 2 + 64,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num       = PIN_LCD_CS,
        .dc_gpio_num       = PIN_LCD_DC,
        .spi_mode          = 0,
        .pclk_hz           = LCD_SPI_CLK_HZ,
        .trans_queue_depth = 10,
        .lcd_cmd_bits      = 8,
        .lcd_param_bits    = 8,
    };
    esp_lcd_panel_io_handle_t io = NULL;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io));

    esp_lcd_panel_dev_config_t pcfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &pcfg, &s_panel));

    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_invert_color(s_panel, true);   /* 官方 BSP 同为 true */
    /* gap：官方 BSP 不设（esp_lcd 默认 0），官方 Arduino 示例亦为 0。
     * 保留这个调用是为了实机若出现上下错位时，只改 board.h 的 LCD_GAP_Y 即可。 */
    esp_lcd_panel_set_gap(s_panel, LCD_GAP_X, LCD_GAP_Y);
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_fb = heap_caps_malloc(LCD_W * LCD_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!s_fb) {
        ESP_LOGE(TAG, "framebuffer alloc failed");
        return false;
    }
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        s_fb[i] = 0x0000;
    }
    lcd_flush();
    ESP_LOGI(TAG, "ST7789 %dx%d ready (gap %d,%d, %d MHz)",
             LCD_W, LCD_H, LCD_GAP_X, LCD_GAP_Y, LCD_SPI_CLK_HZ / 1000000);
    return true;
}

uint16_t *lcd_fb(void)
{
    return s_fb;
}

void lcd_flush(void)
{
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_fb);
}

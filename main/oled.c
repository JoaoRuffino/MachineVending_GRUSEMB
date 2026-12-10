/* ==========================================================================
 * oled.c - Display OLED 128x64 (SSD1306, I2C) da máquina de vendas (GRUSEMB)
 *
 * - Barramento I2C próprio do display: J6, SCL = GPIO25, SDA = GPIO26,
 *   pull-ups de 4,7 kΩ na placa (R15, R16).
 * - Driver novo de I2C (driver/i2c_master.h) + esp_lcd (painel SSD1306).
 * - Só a task_oled fala com o display. As outras tarefas apenas atualizam a
 *   struct "tela" (protegida por spinlock) e acordam a task por notificação.
 * - O texto é desenhado num framebuffer de 1 kB com uma fonte 5x7 própria.
 * ========================================================================== */
#include "grusemb.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"

#define LARGURA         128
#define ALTURA          64
#define TEMPO_AVISO_MS  2500          /* quanto tempo um aviso fica na tela */
#define PERIODO_MS      300           /* atualização mínima (clima, avisos) */
#define GRADE_Y         12            /* grade 3x3: topo                    */
#define GRADE_W         21            /* largura de cada célula             */
#define GRADE_H         14            /* altura de cada célula              */
#define PAINEL_X        68            /* início do painel de informações    */

typedef struct {
    int         sel;
    int         credito;
    vm_estado_t estado;
    char        aviso[48];            /* até 2 linhas separadas por '\n'   */
    int         progresso;            /* barra da mola: 0 a 100 %          */
    TickType_t  aviso_ate;
} tela_t;

static const char *TAG = "oled";
static esp_lcd_panel_handle_t painel;
static TaskHandle_t task_oled_handle;
static uint8_t fb[LARGURA * ALTURA / 8];          /* 8 páginas x 128 colunas */
static tela_t tela = { .estado = ST_AGUARDANDO };
static portMUX_TYPE lock_tela = portMUX_INITIALIZER_UNLOCKED;

/* Fonte 5x7, ASCII 0x20..0x7E; o código 0x7F é o símbolo de grau (°).
 * Cada byte é uma coluna, bit 0 em cima.                                  */
static const uint8_t FONTE[96][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00}, /*   ! " */
    {0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, /* # $ % */
    {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00}, {0x00,0x1C,0x22,0x41,0x00}, /* & ' ( */
    {0x00,0x41,0x22,0x1C,0x00}, {0x08,0x2A,0x1C,0x2A,0x08}, {0x08,0x08,0x3E,0x08,0x08}, /* ) * + */
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00}, /* , - . */
    {0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00}, /* / 0 1 */
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10}, /* 2 3 4 */
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03}, /* 5 6 7 */
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00}, /* 8 9 : */
    {0x00,0x56,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14}, /* ; < = */
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06}, {0x32,0x49,0x79,0x41,0x3E}, /* > ? @ */
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22}, /* A B C */
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x01,0x01}, /* D E F */
    {0x3E,0x41,0x41,0x51,0x32}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00}, /* G H I */
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40}, /* J K L */
    {0x7F,0x02,0x04,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E}, /* M N O */
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46}, /* P Q R */
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F}, /* S T U */
    {0x1F,0x20,0x40,0x20,0x1F}, {0x7F,0x20,0x18,0x20,0x7F}, {0x63,0x14,0x08,0x14,0x63}, /* V W X */
    {0x03,0x04,0x78,0x04,0x03}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00}, /* Y Z [ */
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04}, /* \ ] ^ */
    {0x40,0x40,0x40,0x40,0x40}, {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78}, /* _ ` a */
    {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F}, /* b c d */
    {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x08,0x14,0x54,0x54,0x3C}, /* e f g */
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00}, /* h i j */
    {0x00,0x7F,0x10,0x28,0x44}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78}, /* k l m */
    {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,0x08}, /* n o p */
    {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20}, /* q r s */
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C}, /* t u v */
    {0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C}, /* w x y */
    {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x7F,0x00,0x00}, /* z { | */
    {0x00,0x41,0x36,0x08,0x00}, {0x08,0x04,0x08,0x10,0x08}, {0x00,0x06,0x09,0x09,0x06}, /* } ~ ° */
};
#define GRAU "\x7f"

/* ======================================================== Framebuffer */
static void fb_pixel(int x, int y, bool aceso)
{
    if (x < 0 || x >= LARGURA || y < 0 || y >= ALTURA) return;
    uint8_t *b = &fb[(y / 8) * LARGURA + x];
    uint8_t m = 1 << (y % 8);
    if (aceso) *b |= m; else *b &= ~m;
}

static void fb_caixa(int x, int y, int w, int h, bool aceso)
{
    for (int i = 0; i < w; i++)
        for (int j = 0; j < h; j++) fb_pixel(x + i, y + j, aceso);
}

static void fb_moldura(int x, int y, int w, int h)
{
    for (int i = 0; i < w; i++) { fb_pixel(x + i, y, true); fb_pixel(x + i, y + h - 1, true); }
    for (int j = 0; j < h; j++) { fb_pixel(x, y + j, true); fb_pixel(x + w - 1, y + j, true); }
}

/* Escreve texto; cada caractere ocupa 6x8 pixels vezes a escala. */
static void fb_texto(int x, int y, const char *s, int esc, bool invertido)
{
    for (; *s && *s != '\n'; s++, x += 6 * esc) {
        unsigned char c = (unsigned char)*s;
        const uint8_t *g = FONTE[(c < 0x20 || c > 0x7F) ? '?' - 0x20 : c - 0x20];
        for (int col = 0; col < 6; col++)
            for (int lin = 0; lin < 8; lin++) {
                bool on = col < 5 && ((g[col] >> lin) & 1);
                if (!on && !invertido) continue;
                fb_caixa(x + col * esc, y + lin * esc, esc, esc, on != invertido);
            }
    }
}

static int fb_largura(const char *s, int esc)
{
    int n = 0;
    while (s[n] && s[n] != '\n') n++;
    return n * 6 * esc;
}

static void fb_centro(int y, const char *s, int esc)
{
    fb_texto((LARGURA - fb_largura(s, esc)) / 2, y, s, esc, false);
}

/* ============================================================ Telas */
static void desenhar(const tela_t *t)
{
    char s[32], cod[3];
    produto_t p = vm_produto(t->sel);
    clima_t c = vm_clima();
    bool manut = t->estado == ST_MANUTENCAO;
    vm_codigo(t->sel, cod);
    memset(fb, 0, sizeof(fb));

    /* Cabeçalho invertido: código e nome do produto selecionado */
    fb_caixa(0, 0, LARGURA, 10, true);
    snprintf(s, sizeof(s), manut ? "MANUT %s %s" : "%s %s", cod, p.nome);
    fb_texto(2, 1, s, 1, true);

    bool tem_aviso = t->aviso[0] && (int32_t)(xTaskGetTickCount() - t->aviso_ate) < 0;
    if (tem_aviso) {                                   /* aviso em moldura */
        fb_moldura(0, 14, LARGURA, 36);
        const char *l2 = strchr(t->aviso, '\n');
        if (l2) { fb_centro(20, t->aviso, 1); fb_centro(34, l2 + 1, 1); }
        else    fb_centro(27, t->aviso, 1);
    } else if (t->estado == ST_LIBERANDO) {
        /* Barra de carregamento: moldura de 120x10 e preenchimento proporcional */
        int pct = t->progresso < 0 ? 0 : t->progresso > 100 ? 100 : t->progresso;
        fb_centro(13, "LIBERANDO", 2);
        fb_moldura(4, 32, 120, 10);
        fb_caixa(6, 34, 116 * pct / 100, 6, true);
        snprintf(s, sizeof(s), "Mola girando %d%%", pct);
        fb_centro(45, s, 1);
    } else if (t->estado == ST_RETIRADA) {
        fb_centro(16, "RETIRE", 2);
        fb_centro(38, "o seu produto", 1);
    } else {
        /* Grade 3x3 à esquerda: produto selecionado invertido, esgotado riscado */
        for (int k = 0; k < NUM_PRODUTOS; k++) {
            char kc[3];
            int x = (k % COLUNAS) * GRADE_W, y = GRADE_Y + (k / COLUNAS) * GRADE_H;
            bool marcado = k == t->sel;
            vm_codigo(k, kc);
            fb_moldura(x, y, GRADE_W + 1, GRADE_H + 1);
            if (marcado) fb_caixa(x + 1, y + 1, GRADE_W - 1, GRADE_H - 1, true);
            fb_texto(x + (GRADE_W - 11) / 2 + 1, y + 4, kc, 1, marcado);
            if (vm_produto(k).estoque == 0)                      /* risco = esgotado */
                for (int d = 3; d < GRADE_W - 2; d++) fb_pixel(x + d, y + 7, !marcado);
        }

        /* Painel à direita: dados do produto selecionado */
        snprintf(s, sizeof(s), "R$ %d,%02d", p.preco / 100, p.preco % 100);
        fb_texto(PAINEL_X, 12, s, 1, false);
        if (p.estoque == 0) {
            fb_texto(PAINEL_X, 21, "ESGOTADO", 1, false);
        } else {
            snprintf(s, sizeof(s), "Est %d/%d", p.estoque, ESTOQUE_MAX);
            fb_texto(PAINEL_X, 21, s, 1, false);
        }
        if (manut) {
            fb_texto(PAINEL_X, 33, "BT1 +1 un", 1, false);
            fb_texto(PAINEL_X, 42, "BT2 +0,50", 1, false);
        } else {
            snprintf(s, sizeof(s), "Cred %d,%02d", t->credito / 100, t->credito % 100);
            fb_texto(PAINEL_X, 33, s, 1, false);
            bool pode = t->credito >= p.preco && p.estoque > 0;
            fb_texto(PAINEL_X, 42, pode ? "BT2:compra" : "BT1:moeda", 1, false);
        }
    }

    /* Rodapé: clima e refrigeração */
    if (c.falha) {
        fb_texto(0, 56, "Sensor DHT11: FALHA", 1, false);
    } else {
        snprintf(s, sizeof(s), "%d" GRAU "C  %d%%%s", c.temperatura, c.umidade,
                 c.refrigerando ? "  FRIO ON" : "");
        fb_texto(0, 56, s, 1, false);
    }
}

static void task_oled(void *arg)
{
    while (1) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(PERIODO_MS));
        tela_t t;
        portENTER_CRITICAL(&lock_tela);
        t = tela;
        portEXIT_CRITICAL(&lock_tela);

        desenhar(&t);
        esp_lcd_panel_draw_bitmap(painel, 0, 0, LARGURA, ALTURA, fb);
    }
}

/* ===================================================== Funções públicas */
void vm_oled_init(void)
{
    i2c_master_bus_config_t barramento = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = OLED_SDA_GPIO,
        .scl_io_num = OLED_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,     /* R15/R16 na placa */
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&barramento, &bus));

    if (i2c_master_probe(bus, OLED_ENDERECO, 50) != ESP_OK) {
        ESP_LOGW(TAG, "Display nao respondeu no endereco 0x%02X (J6). Seguindo sem display.",
                 OLED_ENDERECO);
        return;
    }

    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = OLED_ENDERECO,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io));

    esp_lcd_panel_ssd1306_config_t ssd1306 = { .height = ALTURA };
    esp_lcd_panel_dev_config_t painel_cfg = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1,                      /* sem pino de reset no J6 */
        .vendor_config = &ssd1306,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(io, &painel_cfg, &painel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(painel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(painel));
#if OLED_GIRAR_180
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(painel, true, true));
#endif
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(painel, true));

    xTaskCreate(task_oled, "task_oled", 3072, NULL, 1, &task_oled_handle);
    ESP_LOGI(TAG, "Display SSD1306 128x64 iniciado");
}

void vm_tela(int sel, int credito, vm_estado_t estado)
{
    portENTER_CRITICAL(&lock_tela);
    bool mudou = tela.sel != sel || tela.credito != credito || tela.estado != estado;
    if (estado == ST_LIBERANDO && tela.estado != ST_LIBERANDO) tela.progresso = 0;  /* barra começa vazia */
    tela.sel = sel;
    tela.credito = credito;
    tela.estado = estado;
    portEXIT_CRITICAL(&lock_tela);
    if (mudou && task_oled_handle) xTaskNotifyGive(task_oled_handle);
}

void vm_aviso(const char *fmt, ...)
{
    char buf[sizeof(tela.aviso)];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    portENTER_CRITICAL(&lock_tela);
    memcpy(tela.aviso, buf, sizeof(buf));
    tela.aviso_ate = xTaskGetTickCount() + pdMS_TO_TICKS(TEMPO_AVISO_MS);
    portEXIT_CRITICAL(&lock_tela);
    if (task_oled_handle) xTaskNotifyGive(task_oled_handle);
}

void vm_progresso(int pct)
{
    portENTER_CRITICAL(&lock_tela);
    bool mudou = tela.progresso != pct;
    tela.progresso = pct;
    portEXIT_CRITICAL(&lock_tela);
    if (mudou && task_oled_handle) xTaskNotifyGive(task_oled_handle);
}

/* display.c - OLED SSD1306 (I2C): fonte, desenho no framebuffer e telas */
#include "grusemb.h"
#include "display.h"
#include "clima.h"   // temperatura, umidade e refrigerando (rodape)

#include <stdio.h>        // printf, snprintf
#include <stdarg.h>       // funções com "..." (como vm_msg)
#include <string.h>       // strlen, memset
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"        // vTaskDelay
#include "esp_timer.h"            // relógio em microssegundos
#include "driver/i2c_master.h"    // comunicação com o OLED
#include "esp_lcd_panel_io.h"     // driver do display
#include "esp_lcd_panel_ops.h"    // driver do display
#include "esp_lcd_panel_vendor.h" // driver do display (SSD1306)

static esp_lcd_panel_handle_t oled; //display oled
static bool oled_ok = false; // vira true se o display responder
static uint8_t fb[128 * 8]; // imagem do OLED: 8 linhas x 128 colunas
static char mensagem[43]; // última mensagem (2 linhas do OLED)
static int progresso = -1;   // barra (LIBERANDO) da entrega: 0..100 (-1 = oculta)

void vm_display_init(void)
{
    // barramento i2c do display: SDA e SCL
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0, //controlador i2c 0 do esp
        .sda_io_num = OLED_SDA_GPIO, //fio de dados
        .scl_io_num = OLED_SCL_GPIO, //fio de clock
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7, //filtra ruido curto
    };
    i2c_master_bus_handle_t bus;
    i2c_new_master_bus(&bus_cfg, &bus); //cria o barramento, esp é o mestre

    if (i2c_master_probe(bus, 0x3C, 50) != ESP_OK) {   // display responde no 0x3C?
        printf("[OLED] Display nao encontrado: seguindo so com o serial\n");
        return; //sem display a maquina funciona so pelo serial
    }

    // como falar com o display pelo i2c
    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = 0x3C, //endereco do display
        .scl_speed_hz = 400000, //400 kHz
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io);

    // o display em si (controlador SSD1306, 128x64, 1 bit por pixel)
    esp_lcd_panel_ssd1306_config_t ssd1306 = { .height = 64 };
    esp_lcd_panel_dev_config_t painel_cfg = { .bits_per_pixel = 1, .reset_gpio_num = -1, // -1 = sem pino de reset
                                              .vendor_config = &ssd1306 };
    esp_lcd_new_panel_ssd1306(io, &painel_cfg, &oled);
    esp_lcd_panel_reset(oled);
    esp_lcd_panel_init(oled);
    esp_lcd_panel_mirror(oled, true, true);      // gira a imagem 180° (display de ponta-cabeça)
    esp_lcd_panel_disp_on_off(oled, true); //liga a tela
    oled_ok = true; //daqui pra frente pode desenhar
}

// entrega simulada: so a barra de progresso no OLED (sem motor)
void vm_liberar_produto(int sel, int credito)
{
    for (int t = 0; t <= TEMPO_LIBERACAO_MS; t += 100) {  // atualiza a barra a cada 100 ms
        progresso = t * 100 / TEMPO_LIBERACAO_MS; //quanto % ja passou
        vm_tela(sel, credito, ST_LIBERANDO);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    progresso = -1; //esconde a barra
}

// OLED
// fonte 5x7: cada letra tem 5 colunas, cada byte é uma coluna (bit 0 em cima). 0x7F no fim é o simbolo de grau
static const uint8_t FONTE[96][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00}, //   ! "
    {0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, // # $ %
    {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00}, {0x00,0x1C,0x22,0x41,0x00}, // & ' (
    {0x00,0x41,0x22,0x1C,0x00}, {0x08,0x2A,0x1C,0x2A,0x08}, {0x08,0x08,0x3E,0x08,0x08}, // ) * +
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00}, // , - .
    {0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00}, // / 0 1
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10}, // 2 3 4
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03}, // 5 6 7
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00}, // 8 9 :
    {0x00,0x56,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14}, // ; < =
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06}, {0x32,0x49,0x79,0x41,0x3E}, // > ? @
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22}, // A B C
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x01,0x01}, // D E F
    {0x3E,0x41,0x41,0x51,0x32}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00}, // G H I
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40}, // J K L
    {0x7F,0x02,0x04,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E}, // M N O
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46}, // P Q R
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F}, // S T U
    {0x1F,0x20,0x40,0x20,0x1F}, {0x7F,0x20,0x18,0x20,0x7F}, {0x63,0x14,0x08,0x14,0x63}, // V W X
    {0x03,0x04,0x78,0x04,0x03}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00}, // Y Z [
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04}, // \ ] ^
    {0x40,0x40,0x40,0x40,0x40}, {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78}, // _ ` a
    {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F}, // b c d
    {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x08,0x14,0x54,0x54,0x3C}, // e f g
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00}, // h i j
    {0x00,0x7F,0x10,0x28,0x44}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78}, // k l m
    {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,0x08}, // n o p
    {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20}, // q r s
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C}, // t u v
    {0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C}, // w x y
    {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x7F,0x00,0x00}, // z { |
    {0x00,0x41,0x36,0x08,0x00}, {0x08,0x04,0x08,0x10,0x08}, {0x00,0x06,0x09,0x09,0x06}, // } ~ °
};

// desenho no framebuffer (fb). primeiro desenha na memoria, depois manda tudo pro display
#define LARGURA        128
#define ALTURA         64
#define TEMPO_AVISO_US 2500000         // quanto tempo um aviso fica na tela (2,5s)
#define GRADE_Y        12              // grade 3x3: topo
#define GRADE_W        21              // largura de cada celula
#define GRADE_H        14              // altura de cada celula
#define PAINEL_X       68              // onde comeca o painel de info da direita
#define GRAU           "\x7f"          // codigo 0x7F da fonte = simbolo °

static int64_t aviso_ate = 0;          // ate quando a mensagem aparece na moldura

// acende ou apaga 1 pixel. cada byte do fb guarda 8 pixels em pe
static void fb_pixel(int x, int y, bool aceso)
{
    if (x < 0 || x >= LARGURA || y < 0 || y >= ALTURA) return; //fora da tela, ignora
    uint8_t *b = &fb[(y / 8) * LARGURA + x]; //acha o byte do pixel
    uint8_t m = 1 << (y % 8); //acha o bit dentro do byte
    if (aceso) *b |= m; else *b &= ~m;
}

// retangulo cheio
static void fb_caixa(int x, int y, int w, int h, bool aceso)
{
    for (int i = 0; i < w; i++)
        for (int j = 0; j < h; j++) fb_pixel(x + i, y + j, aceso);
}

// so o contorno do retangulo
static void fb_moldura(int x, int y, int w, int h)
{
    for (int i = 0; i < w; i++) { fb_pixel(x + i, y, true); fb_pixel(x + i, y + h - 1, true); }
    for (int j = 0; j < h; j++) { fb_pixel(x, y + j, true); fb_pixel(x + w - 1, y + j, true); }
}

// escreve ate n caracteres; cada um ocupa 6x8 pixels vezes a escala (esc)
static void fb_texto_n(int x, int y, const char *s, int n, int esc, bool invertido)
{
    for (; *s && n > 0; s++, n--, x += 6 * esc) {
        unsigned char c = *s;
        const uint8_t *g = FONTE[(c < 0x20 || c > 0x7F) ? '?' - 0x20 : c - 0x20]; //pega a letra na fonte, se nao existir usa '?'
        for (int col = 0; col < 6; col++)
            for (int lin = 0; lin < 8; lin++) {
                bool on = col < 5 && ((g[col] >> lin) & 1); //6a coluna é o espaco entre letras
                if (!on && !invertido) continue;
                fb_caixa(x + col * esc, y + lin * esc, esc, esc, on != invertido); //invertido = letra apagada em fundo aceso
            }
    }
}

// escreve o texto inteiro
static void fb_texto(int x, int y, const char *s, int esc, bool invertido)
{
    fb_texto_n(x, y, s, strlen(s), esc, invertido);
}

// escreve centralizado na linha
static void fb_centro_n(int y, const char *s, int n, int esc)
{
    fb_texto_n((LARGURA - n * 6 * esc) / 2, y, s, n, esc, false);
}

static void fb_centro(int y, const char *s, int esc)
{
    fb_centro_n(y, s, strlen(s), esc);
}

// mensagem no serial e, por 2,5s, numa moldura no OLED. funciona igual printf
void vm_msg(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(mensagem, sizeof(mensagem), fmt, args); //monta o texto em "mensagem"
    va_end(args);
    printf(">> %s\n", mensagem);
    aviso_ate = esp_timer_get_time() + TEMPO_AVISO_US; //agora + 2,5s
}

// aviso em moldura: ate 2 linhas de 21 caracteres, quebrando no espaco
static void desenhar_aviso(void)
{
    int n = strlen(mensagem);
    fb_moldura(0, 14, LARGURA, 36);
    if (n <= 21) { //cabe em 1 linha
        fb_centro(27, mensagem, 1);
        return;
    }
    int corte = 21;
    while (corte > 0 && mensagem[corte] != ' ') corte--; //volta ate achar um espaco pra nao cortar palavra
    if (corte == 0) corte = 21;                    // palavra sem espaco: corta seco
    const char *resto = mensagem + corte;
    while (*resto == ' ') resto++;
    fb_centro_n(20, mensagem, corte, 1); //1a linha
    fb_centro_n(34, resto, strlen(resto) > 21 ? 21 : strlen(resto), 1); //2a linha
}

// redesenha a tela inteira (chamada toda volta do while da main)
void vm_tela(int sel, int credito, vm_estado_t estado)
{
    char s[32];
    produto_t p = produtos[sel];
    bool manut = estado == ST_MANUTENCAO;
    memset(fb, 0, sizeof(fb)); //apaga tudo antes de desenhar

    // cabecalho invertido: codigo e nome do produto escolhido
    fb_caixa(0, 0, LARGURA, 10, true);
    snprintf(s, sizeof(s), manut ? "MANUT %c%d %s" : "%c%d %s", 'A' + sel / 3, sel % 3 + 1, p.nome);
    fb_texto(2, 1, s, 1, true);

    if (estado == ST_LIBERANDO && progresso >= 0) {
        // barra de carregamento: moldura de 120x10 e preenche conforme o progresso
        fb_centro(13, "LIBERANDO", 2);
        fb_moldura(4, 32, 120, 10);
        fb_caixa(6, 34, 116 * progresso / 100, 6, true);
        snprintf(s, sizeof(s), "Entregando %d%%", progresso);
        fb_centro(45, s, 1);
    } else if (esp_timer_get_time() < aviso_ate) { //tem mensagem recente? mostra ela
        desenhar_aviso();
    } else if (estado == ST_RETIRADA) {
        fb_centro(16, "RETIRE", 2);
        fb_centro(38, "o seu produto", 1);
    } else {
        // grade 3x3 na esquerda: escolhido fica invertido, esgotado fica riscado
        for (int k = 0; k < NUM_PRODUTOS; k++) {
            char cod[3] = { 'A' + k / 3, '1' + k % 3, 0 };
            int x = (k % 3) * GRADE_W, y = GRADE_Y + (k / 3) * GRADE_H; //posicao da celula
            bool marcado = k == sel;
            fb_moldura(x, y, GRADE_W + 1, GRADE_H + 1);
            if (marcado) fb_caixa(x + 1, y + 1, GRADE_W - 1, GRADE_H - 1, true);
            fb_texto(x + (GRADE_W - 11) / 2 + 1, y + 4, cod, 1, marcado);
            if (produtos[k].estoque == 0)                    // risco = esgotado
                for (int d = 3; d < GRADE_W - 2; d++) fb_pixel(x + d, y + 7, !marcado);
        }

        // painel na direita: dados do produto escolhido
        snprintf(s, sizeof(s), "R$ %d,%02d", p.preco / 100, p.preco % 100);
        fb_texto(PAINEL_X, 12, s, 1, false);
        if (p.estoque == 0) {
            fb_texto(PAINEL_X, 21, "ESGOTADO", 1, false);
        } else {
            snprintf(s, sizeof(s), "Est %d/%d", p.estoque, ESTOQUE_MAX);
            fb_texto(PAINEL_X, 21, s, 1, false);
        }
        if (manut) { //na manutencao mostra o que cada botao faz
            fb_texto(PAINEL_X, 33, "BT1 +1 un", 1, false);
            fb_texto(PAINEL_X, 42, "BT2 +0,50", 1, false);
        } else {
            snprintf(s, sizeof(s), "Cred %d,%02d", credito / 100, credito % 100);
            fb_texto(PAINEL_X, 33, s, 1, false);
            bool pode = credito >= p.preco && p.estoque > 0; //ja da pra comprar?
            fb_texto(PAINEL_X, 42, pode ? "BT2:compra" : "BT1:moeda", 1, false);
        }
    }

    // rodape: temperatura e refrigeracao
    if (temperatura < 0) {
        fb_texto(0, 56, "Sensor DHT11: FALHA", 1, false);
    } else {
        snprintf(s, sizeof(s), "%d" GRAU "C  %d%%%s", temperatura, umidade,
                 refrigerando ? "  FRIO ON" : "");
        fb_texto(0, 56, s, 1, false);
    }

    if (oled_ok) esp_lcd_panel_draw_bitmap(oled, 0, 0, LARGURA, ALTURA, fb); //manda a imagem pro display
}

/* ==========================================================================
 * grusemb.c - Funções da máquina de vendas (GRUSEMB)
 * ========================================================================== */
#include "grusemb.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_adc/adc_oneshot.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "nvs_flash.h"

produto_t produtos[NUM_PRODUTOS] = {
    {"Agua 500ml", 300, 8}, {"Refrigerante", 600, 8}, {"Suco",         550, 8},
    {"Cha gelado", 500, 8}, {"Energetico",   900, 6}, {"Chocolate",    450, 8},
    {"Salgadinho", 500, 8}, {"Biscoito",     350, 8}, {"Barra cereal", 250, 8},
};

static QueueHandle_t fila;
static adc_oneshot_unit_handle_t adc;
static nvs_handle_t nvs;
static esp_lcd_panel_handle_t oled;
static bool oled_ok = false;                 /* false: display não respondeu */
static uint8_t fb[128 * 8];                 /* imagem do OLED: 8 linhas x 128 colunas */
static char mensagem[43];                   /* última mensagem (2 linhas do OLED)     */
static int progresso = -1;                  /* barra da entrega: 0..100 (-1 = oculta) */
int temperatura = -1, umidade = -1;         /* globais: rede.c também usa */
bool refrigerando = false;
static int64_t ultimo_bt[2];

/* ============================================================== Configuração */
static void configurar_pino(gpio_num_t pino, gpio_mode_t modo, gpio_int_type_t intr)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << pino),
        .mode = modo,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,   /* pull-downs externos na placa */
        .intr_type = intr
    };
    gpio_config(&io_conf);
}

static void IRAM_ATTR isr_botao(void *arg)
{
    int id = (int)arg;                           /* 0 = BT1, 1 = BT2 */
    int64_t agora = esp_timer_get_time();
    if (agora - ultimo_bt[id] < DEBOUNCE_US) return;
    ultimo_bt[id] = agora;
    vm_evento_t ev = { id == 0 ? EV_BT1 : EV_BT2, 0 };
    xQueueSendFromISR(fila, &ev, NULL);
}

/* Lê o potenciômetro (9 faixas = A1..C3) e a chave SW2 a cada 100 ms */
static void task_potenciometro(void *arg)
{
    int sel = -1, modo = -1;
    while (1) {
        int soma = 0, v;
        for (int i = 0; i < 8; i++) {
            adc_oneshot_read(adc, POT_ADC_CH, &v);
            soma += v;
        }
        int s = (soma / 8) * NUM_PRODUTOS / 4096;
        if (s != sel) {
            sel = s;
            vm_evento_t ev = { EV_SELECAO, sel };
            xQueueSend(fila, &ev, 0);
        }
        int m = gpio_get_level(SW2_GPIO);
        if (m != modo) {
            modo = m;
            vm_evento_t ev = { EV_MODO, modo };
            xQueueSend(fila, &ev, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void iniciar_oled(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = OLED_SDA_GPIO,
        .scl_io_num = OLED_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
    };
    i2c_master_bus_handle_t bus;
    i2c_new_master_bus(&bus_cfg, &bus);

    if (i2c_master_probe(bus, 0x3C, 50) != ESP_OK) {   /* display responde no 0x3C? */
        printf("[OLED] Display nao encontrado: seguindo so com o serial\n");
        return;
    }

    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = 0x3C,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io);

    esp_lcd_panel_ssd1306_config_t ssd1306 = { .height = 64 };
    esp_lcd_panel_dev_config_t painel_cfg = { .bits_per_pixel = 1, .reset_gpio_num = -1,
                                              .vendor_config = &ssd1306 };
    esp_lcd_new_panel_ssd1306(io, &painel_cfg, &oled);
    esp_lcd_panel_reset(oled);
    esp_lcd_panel_init(oled);
    esp_lcd_panel_mirror(oled, true, true);      /* gira a imagem 180° (display de ponta-cabeça) */
    esp_lcd_panel_disp_on_off(oled, true);
    oled_ok = true;
}

void vm_init(void)
{
    /* GPIOs. Os LEDs começam em nível alto (apagados) para não acenderem no boot */
    gpio_set_level(LED_VERMELHO_GPIO, 1);
    gpio_set_level(LED_AMARELO_GPIO, 1);
    gpio_set_level(LED_VERDE_GPIO, 1);
    configurar_pino(LED_VERMELHO_GPIO, GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    configurar_pino(LED_AMARELO_GPIO,  GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    configurar_pino(LED_VERDE_GPIO,    GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    configurar_pino(BUZ_GPIO,          GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    configurar_pino(RELE_GPIO,         GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    configurar_pino(BT1_GPIO, GPIO_MODE_INPUT, GPIO_INTR_POSEDGE);
    configurar_pino(BT2_GPIO, GPIO_MODE_INPUT, GPIO_INTR_POSEDGE);
    configurar_pino(SW2_GPIO, GPIO_MODE_INPUT, GPIO_INTR_DISABLE);
    configurar_pino(DHT_GPIO, GPIO_MODE_INPUT_OUTPUT_OD, GPIO_INTR_DISABLE);
    gpio_set_level(DHT_GPIO, 1);

    /* ADC do potenciômetro */
    adc_oneshot_unit_init_cfg_t unidade = { .unit_id = ADC_UNIT_1 };
    adc_oneshot_new_unit(&unidade, &adc);
    adc_oneshot_chan_cfg_t ch = { .bitwidth = ADC_BITWIDTH_12, .atten = ADC_ATTEN_DB_12 };
    adc_oneshot_config_channel(adc, POT_ADC_CH, &ch);

    /* NVS: carrega os produtos salvos (se existirem) */
    if (nvs_flash_init() != ESP_OK) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_open("vending", NVS_READWRITE, &nvs);
    size_t tam = sizeof(produtos);
    if (nvs_get_blob(nvs, "produtos", produtos, &tam) == ESP_OK)
        printf("[NVS] Estoque restaurado\n");
    else
        vm_salvar();

    iniciar_oled();

    /* Fila de eventos, interrupções e tarefa */
    fila = xQueueCreate(10, sizeof(vm_evento_t));
    gpio_install_isr_service(0);
    gpio_isr_handler_add(BT1_GPIO, isr_botao, (void *)0);
    gpio_isr_handler_add(BT2_GPIO, isr_botao, (void *)1);
    xTaskCreate(task_potenciometro, "task_pot", 2048, NULL, 2, NULL);

    printf("\n=== MAQUINA DE VENDAS - GRUSEMB ===\n"
           "POT: escolhe o produto | BT1: moeda R$ 1,00 | BT2: comprar\n"
           "SW2: manutencao (BT1 repoe, BT2 muda o preco)\n");
}

bool vm_ler_evento(vm_evento_t *ev, int timeout_ms)
{
    return xQueueReceive(fila, ev, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void vm_salvar(void)
{
    nvs_set_blob(nvs, "produtos", produtos, sizeof(produtos));
    nvs_commit(nvs);
}

/* ================================================================ Saídas */
static void led(gpio_num_t pino, bool aceso)
{
    gpio_set_level(pino, !aceso);                /* LED aceso em nível baixo */
}

void vm_leds(vm_estado_t estado)
{
    led(LED_VERDE_GPIO,    estado == ST_AGUARDANDO || estado == ST_LIBERANDO || estado == ST_RETIRADA);
    led(LED_AMARELO_GPIO,  estado == ST_CREDITO || estado == ST_MANUTENCAO);
    led(LED_VERMELHO_GPIO, estado == ST_MANUTENCAO);
}

static void bip(int vezes, int ms)
{
    for (int i = 0; i < vezes; i++) {
        gpio_set_level(BUZ_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(ms));
        gpio_set_level(BUZ_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

/* Cada som é diferente pela quantidade e pela duração dos bipes */
void vm_som(vm_som_t som)
{
    switch (som) {
        case SOM_TECLA:      bip(1, 30);  break;
        case SOM_MOEDA:      bip(1, 120); break;
        case SOM_VENDA:      bip(2, 150); break;
        case SOM_RETIRADA:   bip(1, 500); break;
        case SOM_DEVOLUCAO:  bip(3, 200); break;
        case SOM_MANUTENCAO: bip(2, 400); break;
        case SOM_ERRO:
            led(LED_VERMELHO_GPIO, true);
            bip(4, 60);
            led(LED_VERMELHO_GPIO, false);
            break;
    }
}

/* Entrega simulada: só a barra de progresso no OLED (sem motor) */
void vm_liberar_produto(int sel, int credito)
{
    for (int t = 0; t <= TEMPO_LIBERACAO_MS; t += 100) {  /* barra a cada 100 ms */
        progresso = t * 100 / TEMPO_LIBERACAO_MS;
        vm_tela(sel, credito, ST_LIBERANDO);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    progresso = -1;
}

/* ============================================================== DHT11 */
static int esperar(int nivel, int limite_us)
{
    int64_t t0 = esp_timer_get_time();
    while (gpio_get_level(DHT_GPIO) == nivel)
        if (esp_timer_get_time() - t0 > limite_us) return -1;
    return esp_timer_get_time() - t0;
}

void vm_clima(void)
{
    static portMUX_TYPE trava = portMUX_INITIALIZER_UNLOCKED;
    uint8_t d[5] = {0};
    bool ok = true;

    gpio_set_level(DHT_GPIO, 0);                 /* sinal de início: 20 ms em baixo */
    vTaskDelay(pdMS_TO_TICKS(20));
    portENTER_CRITICAL(&trava);                  /* tempo crítico: sem interrupções */
    gpio_set_level(DHT_GPIO, 1);
    esp_rom_delay_us(30);
    if (esperar(1, 100) < 0 || esperar(0, 100) < 0 || esperar(1, 100) < 0) ok = false;
    for (int i = 0; ok && i < 40; i++) {         /* 40 bits: pulso longo = 1 */
        int alto;
        if (esperar(0, 80) < 0 || (alto = esperar(1, 100)) < 0) ok = false;
        else d[i / 8] = (d[i / 8] << 1) | (alto > 45);
    }
    portEXIT_CRITICAL(&trava);

    if (ok && d[4] == (uint8_t)(d[0] + d[1] + d[2] + d[3])) {
        umidade = d[0];
        temperatura = d[2];
        /* Histerese: entre 24 e 26 °C o relé mantém o estado (não fica estalando) */
        if (temperatura > SETPOINT_C + HISTERESE_C) refrigerando = true;
        else if (temperatura < SETPOINT_C - HISTERESE_C) refrigerando = false;
    } else {
        temperatura = -1;                        /* falha: desliga o relé */
        refrigerando = false;
    }
    gpio_set_level(RELE_GPIO, refrigerando);
}

/* ============================================================== OLED */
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

/* ---------------------------------------------------- Desenho no framebuffer */
#define LARGURA        128
#define ALTURA         64
#define TEMPO_AVISO_US 2500000         /* quanto tempo um aviso fica na tela */
#define GRADE_Y        12              /* grade 3x3: topo                    */
#define GRADE_W        21              /* largura de cada célula             */
#define GRADE_H        14              /* altura de cada célula              */
#define PAINEL_X       68              /* início do painel de informações    */
#define GRAU           "\x7f"          /* código 0x7F da fonte = símbolo °   */

static int64_t aviso_ate = 0;          /* até quando a mensagem aparece em moldura */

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

/* Escreve até n caracteres; cada um ocupa 6x8 pixels vezes a escala */
static void fb_texto_n(int x, int y, const char *s, int n, int esc, bool invertido)
{
    for (; *s && n > 0; s++, n--, x += 6 * esc) {
        unsigned char c = *s;
        const uint8_t *g = FONTE[(c < 0x20 || c > 0x7F) ? '?' - 0x20 : c - 0x20];
        for (int col = 0; col < 6; col++)
            for (int lin = 0; lin < 8; lin++) {
                bool on = col < 5 && ((g[col] >> lin) & 1);
                if (!on && !invertido) continue;
                fb_caixa(x + col * esc, y + lin * esc, esc, esc, on != invertido);
            }
    }
}

static void fb_texto(int x, int y, const char *s, int esc, bool invertido)
{
    fb_texto_n(x, y, s, strlen(s), esc, invertido);
}

static void fb_centro_n(int y, const char *s, int n, int esc)
{
    fb_texto_n((LARGURA - n * 6 * esc) / 2, y, s, n, esc, false);
}

static void fb_centro(int y, const char *s, int esc)
{
    fb_centro_n(y, s, strlen(s), esc);
}

/* Mensagem no serial e, por 2,5 s, em uma moldura no OLED */
void vm_msg(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(mensagem, sizeof(mensagem), fmt, args);
    va_end(args);
    printf(">> %s\n", mensagem);
    aviso_ate = esp_timer_get_time() + TEMPO_AVISO_US;
}

/* Aviso em moldura: até 2 linhas de 21 caracteres, quebrando no espaço */
static void desenhar_aviso(void)
{
    int n = strlen(mensagem);
    fb_moldura(0, 14, LARGURA, 36);
    if (n <= 21) {
        fb_centro(27, mensagem, 1);
        return;
    }
    int corte = 21;
    while (corte > 0 && mensagem[corte] != ' ') corte--;
    if (corte == 0) corte = 21;                    /* palavra sem espaço: corta seco */
    const char *resto = mensagem + corte;
    while (*resto == ' ') resto++;
    fb_centro_n(20, mensagem, corte, 1);
    fb_centro_n(34, resto, strlen(resto) > 21 ? 21 : strlen(resto), 1);
}

void vm_tela(int sel, int credito, vm_estado_t estado)
{
    char s[32];
    produto_t p = produtos[sel];
    bool manut = estado == ST_MANUTENCAO;
    memset(fb, 0, sizeof(fb));

    /* Cabeçalho invertido: código e nome do produto selecionado */
    fb_caixa(0, 0, LARGURA, 10, true);
    snprintf(s, sizeof(s), manut ? "MANUT %c%d %s" : "%c%d %s", 'A' + sel / 3, sel % 3 + 1, p.nome);
    fb_texto(2, 1, s, 1, true);

    if (estado == ST_LIBERANDO && progresso >= 0) {
        /* Barra de carregamento: moldura de 120x10 e preenchimento proporcional */
        fb_centro(13, "LIBERANDO", 2);
        fb_moldura(4, 32, 120, 10);
        fb_caixa(6, 34, 116 * progresso / 100, 6, true);
        snprintf(s, sizeof(s), "Entregando %d%%", progresso);
        fb_centro(45, s, 1);
    } else if (esp_timer_get_time() < aviso_ate) {
        desenhar_aviso();
    } else if (estado == ST_RETIRADA) {
        fb_centro(16, "RETIRE", 2);
        fb_centro(38, "o seu produto", 1);
    } else {
        /* Grade 3x3 à esquerda: produto selecionado invertido, esgotado riscado */
        for (int k = 0; k < NUM_PRODUTOS; k++) {
            char cod[3] = { 'A' + k / 3, '1' + k % 3, 0 };
            int x = (k % 3) * GRADE_W, y = GRADE_Y + (k / 3) * GRADE_H;
            bool marcado = k == sel;
            fb_moldura(x, y, GRADE_W + 1, GRADE_H + 1);
            if (marcado) fb_caixa(x + 1, y + 1, GRADE_W - 1, GRADE_H - 1, true);
            fb_texto(x + (GRADE_W - 11) / 2 + 1, y + 4, cod, 1, marcado);
            if (produtos[k].estoque == 0)                    /* risco = esgotado */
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
            snprintf(s, sizeof(s), "Cred %d,%02d", credito / 100, credito % 100);
            fb_texto(PAINEL_X, 33, s, 1, false);
            bool pode = credito >= p.preco && p.estoque > 0;
            fb_texto(PAINEL_X, 42, pode ? "BT2:compra" : "BT1:moeda", 1, false);
        }
    }

    /* Rodapé: clima e refrigeração */
    if (temperatura < 0) {
        fb_texto(0, 56, "Sensor DHT11: FALHA", 1, false);
    } else {
        snprintf(s, sizeof(s), "%d" GRAU "C  %d%%%s", temperatura, umidade,
                 refrigerando ? "  FRIO ON" : "");
        fb_texto(0, 56, s, 1, false);
    }

    if (oled_ok) esp_lcd_panel_draw_bitmap(oled, 0, 0, LARGURA, ALTURA, fb);
}

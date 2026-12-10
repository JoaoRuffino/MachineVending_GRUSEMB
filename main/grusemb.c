/* ==========================================================================
 * grusemb.c - Implementação das funções da máquina de vendas (GRUSEMB)
 * ========================================================================== */
#include "grusemb.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "driver/ledc.h"
#include "driver/uart.h"
#include "nvs_flash.h"
#include "nvs.h"

static const produto_t PADRAO[NUM_PRODUTOS] = {
    {"Agua 500ml", 300, 8}, {"Refrigerante", 600, 8}, {"Suco",         550, 8},
    {"Cha gelado", 500, 8}, {"Energetico",   900, 6}, {"Chocolate",    450, 8},
    {"Salgadinho", 500, 8}, {"Biscoito",     350, 8}, {"Barra cereal", 250, 8},
};

static produto_t produtos[NUM_PRODUTOS];
static uint32_t caixa, vendas;
static clima_t clima = { .falha = true };
static volatile vm_estado_t estado_leds = ST_AGUARDANDO;

static QueueHandle_t fila_eventos, fila_som;
static SemaphoreHandle_t mutex;            /* protege produtos, caixa e clima */
static adc_oneshot_unit_handle_t adc_handle;
static nvs_handle_t nvs;
static portMUX_TYPE spinlock_dht = portMUX_INITIALIZER_UNLOCKED;
static volatile int64_t ultimo_bt[2];

/* ================================================== Configuração de GPIO */
static void configurar_pino(gpio_num_t pino, gpio_mode_t modo, gpio_pulldown_t pull_down,
                            gpio_int_type_t intr)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << pino),
        .mode = modo,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = pull_down,
        .intr_type = intr
    };
    gpio_config(&io_conf);
}

static void led(gpio_num_t pino, bool aceso)
{
    gpio_set_level(pino, aceso ? LED_ACESO : !LED_ACESO);
}

static void configurar_gpio(void)
{
    /* Saídas. LEDs começam apagados (nível alto) para não piscarem no boot */
    led(LED_VERMELHO_GPIO, false);
    led(LED_AMARELO_GPIO, false);
    led(LED_VERDE_GPIO, false);
    configurar_pino(LED_VERMELHO_GPIO, GPIO_MODE_OUTPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);
    configurar_pino(LED_AMARELO_GPIO,  GPIO_MODE_OUTPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);
    configurar_pino(LED_VERDE_GPIO,    GPIO_MODE_OUTPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);
    configurar_pino(BUZ_GPIO,          GPIO_MODE_OUTPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);
    configurar_pino(RELE_GPIO,         GPIO_MODE_OUTPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);
    configurar_pino(MOSFET_GPIO,       GPIO_MODE_OUTPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);

    /* Entradas: GPIO34, 35 e 39 são só de entrada e NÃO têm pull interno.
     * BT1/BT2 vão ao +3,3 V com pull-down externo de 10 kΩ (R13, R14);
     * a chave SW2 liga o pino ao GND ou ao 3,3 V, então não precisa de pull. */
    configurar_pino(BT1_GPIO, GPIO_MODE_INPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_POSEDGE);
    configurar_pino(BT2_GPIO, GPIO_MODE_INPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_POSEDGE);
    configurar_pino(SW2_GPIO, GPIO_MODE_INPUT, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);

    /* DHT11: 1 fio em dreno aberto (pull-up externo R20) */
    configurar_pino(DHT_GPIO, GPIO_MODE_INPUT_OUTPUT_OD, GPIO_PULLDOWN_DISABLE, GPIO_INTR_DISABLE);
    gpio_set_level(DHT_GPIO, 1);
}

static void configurar_pwm(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz = PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer);

    ledc_channel_config_t canal = {
        .gpio_num = MOSFET_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .intr_type = LEDC_INTR_DISABLE,
        .duty = 0,
        .hpoint = 0
    };
    ledc_channel_config(&canal);

#if BUZZER_PASSIVO
    /* Buzzer passivo: segundo temporizador/canal do LEDC, frequência = nota */
    ledc_timer_config_t timer_buz = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_1,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz = 1000,
        .clk_cfg = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer_buz);

    ledc_channel_config_t canal_buz = {
        .gpio_num = BUZ_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_1,
        .timer_sel = LEDC_TIMER_1,
        .intr_type = LEDC_INTR_DISABLE,
        .duty = 0,
        .hpoint = 0
    };
    ledc_channel_config(&canal_buz);
#endif
}

static void configurar_adc(void)
{
    adc_oneshot_unit_init_cfg_t unidade = { .unit_id = POT_ADC_UNIT };
    adc_oneshot_new_unit(&unidade, &adc_handle);
    adc_oneshot_chan_cfg_t canal = { .bitwidth = ADC_BITWIDTH_12, .atten = ADC_ATTEN_DB_12 };
    adc_oneshot_config_channel(adc_handle, POT_ADC_CH, &canal);
}

/* ============================================================ Memória NVS */
static void salvar_nvs(void)
{
    nvs_set_blob(nvs, "produtos", produtos, sizeof(produtos));
    nvs_set_u32(nvs, "caixa", caixa);
    nvs_set_u32(nvs, "vendas", vendas);
    nvs_commit(nvs);
}

static void carregar_nvs(void)
{
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_open("vending", NVS_READWRITE, &nvs);

    size_t tam = sizeof(produtos);
    bool ok = nvs_get_blob(nvs, "produtos", produtos, &tam) == ESP_OK && tam == sizeof(produtos);
    for (int i = 0; ok && i < NUM_PRODUTOS; i++)          /* valida o que veio da flash */
        ok = vm_preco_valido(produtos[i].preco) && produtos[i].estoque <= ESTOQUE_MAX;

    if (ok) {
        nvs_get_u32(nvs, "caixa", &caixa);
        nvs_get_u32(nvs, "vendas", &vendas);
        printf("[NVS] Estoque restaurado (%lu vendas)\n", (unsigned long)vendas);
    } else {
        memcpy(produtos, PADRAO, sizeof(produtos));
        caixa = vendas = 0;
        salvar_nvs();
        printf("[NVS] Dados ausentes ou invalidos: padrao de fabrica carregado\n");
    }
}

/* ======================================================== Interrupções */
static void IRAM_ATTR isr_botao(void *arg)
{
    int id = (int)(intptr_t)arg;                     /* 0 = BT1, 1 = BT2 */
    int64_t agora = esp_timer_get_time();
    if (agora - ultimo_bt[id] < DEBOUNCE_US) return;
    ultimo_bt[id] = agora;

    vm_evento_t ev = { id == 0 ? EV_BT1 : EV_BT2, 0 };
    BaseType_t acordou = pdFALSE;
    xQueueSendFromISR(fila_eventos, &ev, &acordou);
    if (acordou) portYIELD_FROM_ISR();
}

/* ============================================================== DHT11 */
static int dht_esperar(int nivel, int timeout_us)
{
    int64_t t0 = esp_timer_get_time();
    while (gpio_get_level(DHT_GPIO) == nivel)
        if (esp_timer_get_time() - t0 > timeout_us) return -1;
    return (int)(esp_timer_get_time() - t0);
}

static bool dht11_ler(int *temperatura, int *umidade)
{
    uint8_t d[5] = {0};
    bool ok = true;

    gpio_set_level(DHT_GPIO, 0);                     /* pulso de início (>18 ms) */
    vTaskDelay(pdMS_TO_TICKS(20));

    portENTER_CRITICAL(&spinlock_dht);               /* leitura dos 40 bits */
    gpio_set_level(DHT_GPIO, 1);
    esp_rom_delay_us(30);
    if (dht_esperar(1, 100) < 0 || dht_esperar(0, 100) < 0 || dht_esperar(1, 100) < 0) ok = false;
    for (int i = 0; ok && i < 40; i++) {
        int alto;
        if (dht_esperar(0, 80) < 0 || (alto = dht_esperar(1, 100)) < 0) { ok = false; break; }
        d[i / 8] = (d[i / 8] << 1) | (alto > 45);    /* ~27 us = 0, ~70 us = 1 */
    }
    portEXIT_CRITICAL(&spinlock_dht);
    gpio_set_level(DHT_GPIO, 1);

    if (!ok || (uint8_t)(d[0] + d[1] + d[2] + d[3]) != d[4]) return false;
    *umidade = d[0];
    *temperatura = d[2];
    return true;
}

/* ============================================================== Tarefas */
/* Potenciômetro (9 faixas = A1..C3) e chave SW2 -> fila de eventos.
 * SW2 fica no GPIO39 e é lida por varredura (sem interrupção): no ESP32 o
 * GPIO36/39 pode gerar pulsos falsos de interrupção quando o ADC1 é usado. */
static void task_entradas(void *arg)
{
    int sel = -1, candidata = -1, repeticoes = 0, modo = -1;
    while (1) {
        int soma = 0, v = 0;
        for (int i = 0; i < 8; i++) {
            adc_oneshot_read(adc_handle, POT_ADC_CH, &v);
            soma += v;
        }
        int s = (soma / 8) * NUM_PRODUTOS / 4096;
        repeticoes = (s == candidata) ? repeticoes + 1 : 0;   /* filtro: 3 leituras iguais */
        candidata = s;
        if (repeticoes >= 3 && s != sel) {
            sel = s;
            vm_evento_t ev = { EV_SELECAO, sel };
            xQueueSend(fila_eventos, &ev, 0);
        }

        int m = gpio_get_level(SW2_GPIO);
        if (m != modo) {
            modo = m;
            vm_evento_t ev = { EV_MODO, modo };
            xQueueSend(fila_eventos, &ev, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/* Refrigeração: lê o DHT11 a cada 2 s e aciona o relé com histerese */
static void task_clima(void *arg)
{
    int falhas = 0;
    TickType_t ultimo = xTaskGetTickCount();
    while (1) {
        xTaskDelayUntil(&ultimo, pdMS_TO_TICKS(2000));
        int t, u;
        bool ok = dht11_ler(&t, &u);

        xSemaphoreTake(mutex, portMAX_DELAY);
        if (ok) {
            falhas = 0;
            clima.temperatura = t;
            clima.umidade = u;
            clima.falha = false;
            if (t >= SETPOINT_C + HISTERESE_C) clima.refrigerando = true;
            else if (t <= SETPOINT_C - HISTERESE_C) clima.refrigerando = false;
        } else if (++falhas >= 3) {
            clima.falha = true;
            clima.refrigerando = false;               /* falha segura */
        }
        gpio_set_level(RELE_GPIO, clima.refrigerando);
        xSemaphoreGive(mutex);
    }
}

/* ================================================================= Sons
 * Notas (Hz): C5 523, D5 587, E5 659, G5 784, A5 880, B5 988, C6 1047,
 *             E6 1319, G6 1568. Cada melodia termina com {0, 0}.        */
static const nota_t SOM_INICIO_N[]     = {{523,90},{659,90},{784,90},{1047,220},{0,0}};
static const nota_t SOM_TECLA_N[]      = {{1568,25},{0,0}};
static const nota_t SOM_SELECAO_N[]    = {{2093,8},{0,0}};
static const nota_t SOM_MOEDA_N[]      = {{988,70},{1319,260},{0,0}};
static const nota_t SOM_VENDA_N[]      = {{784,110},{1047,110},{1319,110},{1568,300},{0,0}};
static const nota_t SOM_RETIRADA_N[]   = {{1319,250},{1047,400},{0,0}};
static const nota_t SOM_DEVOLUCAO_N[]  = {{1047,300},{0,60},{784,120},{523,120},{0,0}};
static const nota_t SOM_MANUTENCAO_N[] = {{880,350},{0,120},{880,350},{0,0}};
static const nota_t SOM_ERRO_N[]       = {{220,90},{0,50},{220,90},{0,50},{220,90},{0,0}};

static const nota_t *const MELODIAS[NUM_SONS] = {
    [SOM_INICIO] = SOM_INICIO_N,     [SOM_TECLA] = SOM_TECLA_N,
    [SOM_SELECAO] = SOM_SELECAO_N,   [SOM_MOEDA] = SOM_MOEDA_N,
    [SOM_VENDA] = SOM_VENDA_N,       [SOM_RETIRADA] = SOM_RETIRADA_N,
    [SOM_DEVOLUCAO] = SOM_DEVOLUCAO_N, [SOM_MANUTENCAO] = SOM_MANUTENCAO_N,
    [SOM_ERRO] = SOM_ERRO_N,
};

static void buzzer(uint16_t freq)
{
#if BUZZER_PASSIVO
    if (freq) ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_1, freq);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, freq ? 512 : 0);   /* 50 % */
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
#else
    gpio_set_level(BUZ_GPIO, freq ? 1 : 0);   /* buzzer ativo: só o ritmo */
#endif
}

static void tocar(vm_som_t som)
{
    for (const nota_t *n = MELODIAS[som]; n->ms; n++) {
        buzzer(n->freq);
        vTaskDelay(pdMS_TO_TICKS(n->ms));
        buzzer(0);
        if (n->freq) vTaskDelay(pdMS_TO_TICKS(20));   /* separa as notas */
    }
}

/* LEDs e buzzer: sons chegam por fila, LEDs seguem o estado da máquina */
static void task_sinal(void *arg)
{
    vm_som_t som;
    bool pisca = false;
    while (1) {
        if (xQueueReceive(fila_som, &som, pdMS_TO_TICKS(250)) == pdTRUE) {
            if (som == SOM_ERRO) led(LED_VERMELHO_GPIO, true);   /* pisca o vermelho */
            if (som < NUM_SONS) tocar(som);
        }
        pisca = !pisca;
        vm_estado_t e = estado_leds;
        led(LED_VERDE_GPIO,    e == ST_AGUARDANDO || ((e == ST_LIBERANDO || e == ST_RETIRADA) && pisca));
        led(LED_AMARELO_GPIO,  e == ST_CREDITO || (e == ST_MANUTENCAO && pisca));
        led(LED_VERMELHO_GPIO, vm_clima().falha);
    }
}

/* Terminal de manutenção na UART (J5): status | preco A1 350 | repor A1 5 */
static void responder(const char *fmt, ...)
{
    char buf[128];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n < 0) return;
    if (n >= (int)sizeof(buf)) n = sizeof(buf) - 1;  /* texto truncado: não ler além do buffer */
    uart_write_bytes(CONSOLE_UART, buf, n);
}

static void executar_comando(const char *linha)
{
    char cmd[12] = "", cod[4] = "";
    int valor = 0;
    int n = sscanf(linha, "%11s %3s %d", cmd, cod, &valor);
    int l = toupper((unsigned char)cod[0]) - 'A', c = cod[1] - '1';
    int i = (n == 3 && l >= 0 && l < LINHAS && c >= 0 && c < COLUNAS) ? l * COLUNAS + c : -1;

    if (strcmp(cmd, "status") == 0) {
        char k[3];
        clima_t cl = vm_clima();
        for (int j = 0; j < NUM_PRODUTOS; j++) {
            produto_t p = vm_produto(j);
            vm_codigo(j, k);
            responder(" %s  %-13s R$ %2d,%02d  est. %2d\r\n", k, p.nome, p.preco / 100, p.preco % 100, p.estoque);
        }
        responder(" Caixa R$ %lu,%02lu | Vendas %lu | %d C | Rele %s\r\n",
                  (unsigned long)(caixa / 100), (unsigned long)(caixa % 100), (unsigned long)vendas,
                  cl.temperatura, cl.refrigerando ? "ON" : "OFF");
    } else if (strcmp(cmd, "preco") == 0 && i >= 0) {
        responder(vm_definir_preco(i, valor) ? "OK\r\n" : "Preco invalido (50 a 1000, multiplo de 50)\r\n");
    } else if (strcmp(cmd, "repor") == 0 && i >= 0) {
        responder(vm_repor(i, valor) ? "OK\r\n" : "Quantidade invalida\r\n");
    } else {
        responder("Comandos: status | preco A1 350 | repor A1 5\r\n");
    }
}

static void task_console(void *arg)
{
    char linha[48];
    int n = 0;
    uint8_t c;
    while (1) {
        if (uart_read_bytes(CONSOLE_UART, &c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\r' || c == '\n') {
            if (n > 0) { linha[n] = '\0'; executar_comando(linha); n = 0; }
        } else if (n < (int)sizeof(linha) - 1) {
            linha[n++] = c;
        }
    }
}

static void configurar_uart(void)
{
    uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT
    };
    uart_driver_install(CONSOLE_UART, 256, 0, 0, NULL, 0);
    uart_param_config(CONSOLE_UART, &cfg);
    if (CONSOLE_UART != UART_NUM_0)
        uart_set_pin(CONSOLE_UART, UART_TX_GPIO, UART_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

/* ===================================================== Funções públicas */
void vm_init(void)
{
    configurar_gpio();
    configurar_pwm();
    configurar_adc();
    configurar_uart();

    mutex = xSemaphoreCreateMutex();
    fila_eventos = xQueueCreate(16, sizeof(vm_evento_t));
    fila_som = xQueueCreate(8, sizeof(vm_som_t));
    carregar_nvs();

    gpio_install_isr_service(0);
    gpio_isr_handler_add(BT1_GPIO, isr_botao, (void *)0);
    gpio_isr_handler_add(BT2_GPIO, isr_botao, (void *)1);

    vm_oled_init();

    xTaskCreate(task_entradas, "task_entradas", 3072, NULL, 3, NULL);
    xTaskCreate(task_clima,    "task_clima",    3072, NULL, 2, NULL);
    xTaskCreate(task_sinal,    "task_sinal",    2048, NULL, 2, NULL);
    xTaskCreate(task_console,  "task_console",  3072, NULL, 1, NULL);
    vm_som(SOM_INICIO);

    printf("\n============================================\n"
           "     MAQUINA DE VENDAS - GRUSEMB (ESP32)\n"
           "============================================\n"
           "POT : seleciona o produto (A1 a C3)\n"
           "BT1 : insere R$ 1,00   | manutencao: repoe 1 un.\n"
           "BT2 : compra           | manutencao: preco + R$ 0,50\n"
           "SW2 : modo manutencao\n"
           "============================================\n");
}

bool vm_ler_evento(vm_evento_t *ev, uint32_t timeout_ms)
{
    return xQueueReceive(fila_eventos, ev, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

produto_t vm_produto(int i)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    produto_t p = produtos[i];
    xSemaphoreGive(mutex);
    return p;
}

bool vm_vender(int i)
{
    bool ok = false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (produtos[i].estoque > 0) {
        produtos[i].estoque--;
        caixa += produtos[i].preco;
        vendas++;
        salvar_nvs();
        ok = true;
    }
    xSemaphoreGive(mutex);
    return ok;
}

bool vm_repor(int i, int qtd)
{
    bool ok = false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (qtd > 0 && produtos[i].estoque + qtd <= ESTOQUE_MAX) {
        produtos[i].estoque += qtd;
        salvar_nvs();
        ok = true;
    }
    xSemaphoreGive(mutex);
    return ok;
}

bool vm_definir_preco(int i, int preco)
{
    if (!vm_preco_valido(preco)) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    produtos[i].preco = preco;
    salvar_nvs();
    xSemaphoreGive(mutex);
    return true;
}

bool vm_preco_valido(int preco)
{
    return preco >= PRECO_MIN && preco <= PRECO_MAX && preco % PRECO_PASSO == 0;
}

void vm_codigo(int i, char cod[3])
{
    cod[0] = 'A' + i / COLUNAS;
    cod[1] = '1' + i % COLUNAS;
    cod[2] = '\0';
}

void vm_liberar_produto(void)
{
    /* Gira a mola pelo tempo TEMPO_MOTOR_MS e atualiza a barra do OLED a cada
     * 50 ms. Nos primeiros 300 ms o PWM sobe aos poucos (partida suave). */
    const int passo_ms = 50, rampa_ms = 300;
    for (int t = 0; t < TEMPO_MOTOR_MS; t += passo_ms) {
        int duty = t < rampa_ms ? DUTY_MOTOR * t / rampa_ms : DUTY_MOTOR;
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty * 1023 / 100);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        vm_progresso(t * 100 / TEMPO_MOTOR_MS);
        vTaskDelay(pdMS_TO_TICKS(passo_ms));
    }
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    vm_progresso(100);
}

void vm_leds(vm_estado_t estado) { estado_leds = estado; }
void vm_som(vm_som_t som)        { xQueueSend(fila_som, &som, 0); }

clima_t vm_clima(void)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    clima_t c = clima;
    xSemaphoreGive(mutex);
    return c;
}

void vm_valor(const char *texto, int centavos)
{
    printf("%s R$ %d,%02d", texto, centavos / 100, centavos % 100);
}

void vm_mostrar(int sel, int credito, vm_estado_t estado)
{
    char cod[3];
    produto_t p = vm_produto(sel);
    clima_t c = vm_clima();
    vm_codigo(sel, cod);
    printf("[%s] %-13s|", cod, p.nome);
    vm_valor("", p.preco);
    printf(" | estoque %d/%d |", p.estoque, ESTOQUE_MAX);
    if (estado == ST_MANUTENCAO) printf(" MANUTENCAO");
    else vm_valor(" credito", credito);
    if (c.falha) printf(" | sensor: FALHA\n");
    else printf(" | %d C%s\n", c.temperatura, c.refrigerando ? " (refrigerando)" : "");
}

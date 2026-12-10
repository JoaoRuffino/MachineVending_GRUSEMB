#ifndef grusemb_h
#define grusemb_h

/* ==========================================================================
 * grusemb.h - Máquina de vendas (vending machine) - Projeto Final GRUSEMB
 * Pinos, constantes, tipos e assinaturas das funções da placa.
 * ========================================================================== */
#include <stdint.h>
#include <stdbool.h>
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* ------------------------------------------------------------ Pinagem ----
 * Conforme o esquemático/placa Avaliacao_1 (U2 = ESP32 DevKit V1, 38 pinos).
 * ------------------------------------------------------------------------- */
#define LED_VERMELHO_GPIO  GPIO_NUM_18   /* D2 (/LD_R): erro / falha sensor */
#define LED_AMARELO_GPIO   GPIO_NUM_19   /* D5 (/LD_Y): crédito / manutenção*/
#define LED_VERDE_GPIO     GPIO_NUM_23   /* D6 (/LD_G): pronta / liberando  */
#define LED_ACESO          0             /* LEDs ativos em BAIXO: ânodo no
                                            3,3 V (R1-R3), cátodo no GPIO   */
#define BUZ_GPIO           GPIO_NUM_4    /* /BUZ -> R4 -> Q4 (BC547) -> BZ1 */
#define BT1_GPIO           GPIO_NUM_34   /* /BT1 moeda | manut.: repor
                                            (só entrada; pull-down R13)     */
#define BT2_GPIO           GPIO_NUM_35   /* /BT2 comprar | manut.: preço
                                            (só entrada; pull-down R14)     */
#define SW2_GPIO           GPIO_NUM_39   /* /BT3 chave com trava SW2: modo
                                            manutenção (só entrada; a chave
                                            liga o pino ao GND ou ao 3,3 V) */
#define DHT_GPIO           GPIO_NUM_27   /* /DHT -> J7 (pull-up R20)        */
#define RELE_GPIO          GPIO_NUM_33   /* /RELAY_CTRL -> U6 -> Q2 -> K2   */
#define MOSFET_GPIO        GPIO_NUM_32   /* /MOSFET_CTRL -> U7 -> Q3 (J3)   */
#define UART_TX_GPIO       GPIO_NUM_17   /* /UART_TX -> J5 pino 4           */
#define UART_RX_GPIO       GPIO_NUM_16   /* /UART_RX -> J5 pino 3           */
#define OLED_SCL_GPIO      GPIO_NUM_25   /* /I2C_SCL_DIS -> J6 (pull-up R16)*/
#define OLED_SDA_GPIO      GPIO_NUM_26   /* /I2C_SDA_DIS -> J6 (pull-up R15)*/
#define I2C_EXT_SCL_GPIO   GPIO_NUM_22   /* /I2C_SCL -> J4 (pull-up R18)    */
#define I2C_EXT_SDA_GPIO   GPIO_NUM_21   /* /I2C_SDA -> J4 (pull-up R17)    */
#define POT_ADC_UNIT       ADC_UNIT_1
#define POT_ADC_CH         ADC_CHANNEL_0 /* GPIO36 (SENSOR_VP): /POT, RV1   */

/* --------------------------------------------------------- Parâmetros ---- */
#define LINHAS             3             /* A, B, C */
#define COLUNAS            3             /* 1, 2, 3 */
#define NUM_PRODUTOS       (LINHAS * COLUNAS)
#define VALOR_MOEDA        100           /* centavos: BT1 = R$ 1,00         */
#define PRECO_MIN          50
#define PRECO_MAX          1000
#define PRECO_PASSO        50
#define ESTOQUE_MAX        10
#define TEMPO_CREDITO_MS   30000         /* devolve o crédito sem uso       */
#define TEMPO_MOTOR_MS     3000          /* giro da mola (barra no OLED)    */
#define TEMPO_RETIRADA_MS  5000          /* porta aberta para retirar       */
#define DUTY_MOTOR         80            /* % do PWM no MOSFET              */
#define PWM_FREQ_HZ        200           /* PC817 é lento: PWM baixo        */
#define SETPOINT_C         25            /* termostato da refrigeração      */
#define HISTERESE_C        1
#define DEBOUNCE_US        200000LL
#define CONSOLE_UART       UART_NUM_2    /* UART_NUM_0 = cabo USB do ESP32  */
#define OLED_ENDERECO      0x3C          /* SSD1306 128x64 (alguns: 0x3D)   */
#define OLED_GIRAR_180     0             /* 1 se a imagem ficar de ponta-cabeça */
#define BUZZER_PASSIVO     0             /* 1 = buzzer passivo: toca as notas
                                            com PWM (melodias). 0 = buzzer
                                            ativo: só liga/desliga (ritmos) */

/* -------------------------------------------------------------- Tipos ---- */
typedef enum {
    ST_AGUARDANDO = 0,   /* sem crédito, esperando moeda   */
    ST_CREDITO,          /* com crédito, esperando compra  */
    ST_LIBERANDO,        /* motor girando a espiral        */
    ST_RETIRADA,         /* porta aberta, esperando retirar*/
    ST_MANUTENCAO        /* SW2 ligada: repor e mudar preço*/
} vm_estado_t;

typedef enum {
    EV_BT1,              /* botão 1 (interrupção)          */
    EV_BT2,              /* botão 2 (interrupção)          */
    EV_SELECAO,          /* potenciômetro mudou de faixa   */
    EV_MODO              /* chave SW2 mudou de posição     */
} vm_evento_tipo_t;

typedef struct {
    vm_evento_tipo_t tipo;
    int valor;
} vm_evento_t;

typedef enum {
    SOM_INICIO,          /* máquina ligada (escala subindo)     */
    SOM_TECLA,           /* clique curto                        */
    SOM_SELECAO,         /* tique ao girar o potenciômetro      */
    SOM_MOEDA,           /* "plim" de moeda                     */
    SOM_VENDA,           /* melodia de compra concluída         */
    SOM_RETIRADA,        /* "ding-dong": porta fechou           */
    SOM_DEVOLUCAO,       /* escala descendo: crédito devolvido  */
    SOM_MANUTENCAO,      /* dois bipes longos: entrou/saiu      */
    SOM_ERRO,            /* três bipes graves                   */
    NUM_SONS
} vm_som_t;

typedef struct {
    uint16_t freq;       /* Hz (0 = pausa)                      */
    uint16_t ms;         /* duração da nota                     */
} nota_t;

typedef struct {
    char     nome[16];
    uint16_t preco;      /* centavos */
    uint8_t  estoque;
} produto_t;

typedef struct {
    int  temperatura;
    int  umidade;
    bool falha;
    bool refrigerando;
} clima_t;

/* ----------------------------------------------------------- Funções ---- */
void      vm_init(void);                                 /* GPIO, PWM, ADC, NVS, ISR e tarefas */
bool      vm_ler_evento(vm_evento_t *ev, uint32_t timeout_ms);

produto_t vm_produto(int i);
bool      vm_vender(int i);                              /* baixa estoque e soma no caixa */
bool      vm_repor(int i, int qtd);
bool      vm_definir_preco(int i, int preco);
bool      vm_preco_valido(int preco);
void      vm_codigo(int i, char cod[3]);                 /* 0 -> "A1" ... 8 -> "C3" */

void      vm_liberar_produto(void);                      /* PWM no MOSFET com partida suave */
void      vm_leds(vm_estado_t estado);
void      vm_som(vm_som_t som);
clima_t   vm_clima(void);

void      vm_mostrar(int sel, int credito, vm_estado_t estado);
void      vm_valor(const char *texto, int centavos);     /* imprime "texto R$ x,yy" */

/* Display OLED (oled.c) */
void      vm_oled_init(void);                            /* I2C + SSD1306 + task_oled */
void      vm_tela(int sel, int credito, vm_estado_t estado); /* atualiza o que a tela mostra */
void      vm_aviso(const char *fmt, ...);                /* aviso de ~2,5 s (até 2 linhas, '\n') */
void      vm_progresso(int pct);                         /* barra de carregamento (0 a 100 %) */

#endif

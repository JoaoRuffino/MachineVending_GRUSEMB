#ifndef grusemb_h
#define grusemb_h

/* ==========================================================================
 * grusemb.h - Máquina de vendas (vending machine) - Projeto Final GRUSEMB
 * Pinos, constantes, tipos e assinaturas das funções.
 * ========================================================================== */
#include <stdint.h>
#include <stdbool.h>
#include "driver/gpio.h"

/* ------------------------------------------------------------ Pinagem ---- */
#define LED_VERMELHO_GPIO  GPIO_NUM_18   /* LEDs ativos em BAIXO            */
#define LED_AMARELO_GPIO   GPIO_NUM_19
#define LED_VERDE_GPIO     GPIO_NUM_23
#define BUZ_GPIO           GPIO_NUM_4
#define BT1_GPIO           GPIO_NUM_34   /* moeda   | manutenção: repor     */
#define BT2_GPIO           GPIO_NUM_35   /* comprar | manutenção: preço     */
#define SW2_GPIO           GPIO_NUM_39   /* chave com trava: manutenção     */
#define DHT_GPIO           GPIO_NUM_27
#define RELE_GPIO          GPIO_NUM_33   /* refrigeração                    */
#define MOSFET_GPIO        GPIO_NUM_32   /* motor da mola (PWM)             */
#define OLED_SCL_GPIO      GPIO_NUM_25
#define OLED_SDA_GPIO      GPIO_NUM_26
#define POT_ADC_CH         ADC_CHANNEL_0 /* GPIO36 (ADC1)                   */

/* --------------------------------------------------------- Parâmetros ---- */
#define NUM_PRODUTOS       9             /* matriz 3x3: A1..C3              */
#define VALOR_MOEDA        100           /* centavos (R$ 1,00)              */
#define PRECO_MIN          50
#define PRECO_MAX          1000
#define PRECO_PASSO        50
#define ESTOQUE_MAX        10
#define TEMPO_CREDITO_MS   30000         /* devolve o crédito sem uso       */
#define TEMPO_MOTOR_MS     3000          /* giro da mola                    */
#define TEMPO_RETIRADA_MS  5000          /* porta aberta                    */
#define DUTY_MOTOR         80            /* % do PWM no MOSFET              */
#define SETPOINT_C         25            /* termostato da refrigeração      */
#define HISTERESE_C        1             /* liga acima de 26, desliga abaixo de 24 */
#define DEBOUNCE_US        200000

/* ------------------------------------------------- Wi-Fi e MQTT (rede.c) ---- */
#define WIFI_SSID          "NOME_DA_REDE"                 /* rede de 2,4 GHz, WPA2 */
#define WIFI_SENHA         "SENHA_DA_REDE"
#define MQTT_BROKER        "mqtt://192.168.0.10:1883"     /* IP do PC com o Node-RED */

/* -------------------------------------------------------------- Tipos ---- */
typedef enum { ST_AGUARDANDO, ST_CREDITO, ST_LIBERANDO, ST_RETIRADA, ST_MANUTENCAO } vm_estado_t;
typedef enum { EV_BT1, EV_BT2, EV_SELECAO, EV_MODO } vm_evento_tipo_t;
typedef enum { SOM_TECLA, SOM_MOEDA, SOM_VENDA, SOM_RETIRADA, SOM_DEVOLUCAO,
               SOM_MANUTENCAO, SOM_ERRO } vm_som_t;

typedef struct {
    vm_evento_tipo_t tipo;
    int valor;
} vm_evento_t;

typedef struct {
    char     nome[14];
    uint16_t preco;      /* centavos */
    uint8_t  estoque;
} produto_t;

extern produto_t produtos[NUM_PRODUTOS];
extern int  temperatura, umidade;          /* última leitura do DHT11 (-1 = falha) */
extern bool refrigerando;                  /* relé da refrigeração ligado?        */

/* ----------------------------------------------------------- Funções ---- */
void vm_init(void);                                    /* hardware, NVS, ISR e tarefa do potenciômetro */
bool vm_ler_evento(vm_evento_t *ev, int timeout_ms);
void vm_salvar(void);                                  /* grava produtos na NVS */
void vm_liberar_produto(int sel, int credito);         /* motor + barra no OLED */
void vm_clima(void);                                   /* lê DHT11 e liga/desliga o relé */
void vm_leds(vm_estado_t estado);
void vm_som(vm_som_t som);
void vm_msg(const char *fmt, ...);                     /* mensagem no serial e no OLED */
void vm_tela(int sel, int credito, vm_estado_t estado);/* redesenha o OLED */

/* rede.c */
void vm_rede_init(void);                               /* Wi-Fi + cliente MQTT */
void vm_publicar_status(int sel, int credito, vm_estado_t estado);
void vm_publicar_venda(int sel);

#endif

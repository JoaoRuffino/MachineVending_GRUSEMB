#ifndef grusemb_h
#define grusemb_h

/* ==========================================================================
 * grusemb.h - Máquina de vendas (vending machine) - Projeto Final GRUSEMB
 * Pinos, constantes, tipos e assinaturas das funções.
 * ========================================================================== */
#include <stdint.h>
#include <stdbool.h>
#include "driver/gpio.h"

// Pinagem
#define LED_VERMELHO_GPIO  GPIO_NUM_18   // LEDs ativos em BAIXO
#define LED_AMARELO_GPIO   GPIO_NUM_19
#define LED_VERDE_GPIO     GPIO_NUM_23
#define BUZ_GPIO           GPIO_NUM_4
#define BT1_GPIO           GPIO_NUM_34   // moeda   | manutenção: repor
#define BT2_GPIO           GPIO_NUM_35   //comprar | manutenção: preço
#define SW2_GPIO           GPIO_NUM_39   //chave com trava: modo manutenção
#define DHT_GPIO           GPIO_NUM_27
#define RELE_GPIO          GPIO_NUM_33   // refrigeração
#define OLED_SCL_GPIO      GPIO_NUM_25
#define OLED_SDA_GPIO      GPIO_NUM_26
#define POT_ADC_CH         ADC_CHANNEL_0 // GPIO36 (ADC1)

// Para cálculo da maquina de vendas
#define NUM_PRODUTOS       9             // matriz 3x3: A1..C3 
#define VALOR_MOEDA        100           // centavos (R$ 1,00) - não usar float devido a possíveis erros de calculo
#define PRECO_MIN          50            // preco minimo de um produto
#define PRECO_MAX          1000          // preco maximo de um produto
#define PRECO_PASSO        50            // o quanto o preco sobe a cada clique em BT2
#define ESTOQUE_MAX        10            // maximo de unidade por produto -> bt1 repõe a cada clique
#define TEMPO_CREDITO_MS   30000         // devolve o credito se ficar sem uso por 30s
#define TEMPO_LIBERACAO_MS 3000          // tempo da barra "LIBERANDO" no OLED
#define TEMPO_RETIRADA_MS  5000          // 5 s de porta "aberta"
#define SETPOINT_C         25            // termostato da refrigeração
#define HISTERESE_C        1             // a ideia é que ligue acima de 26, desligue abaixo de 24
#define DEBOUNCE_US        200000

// Wifi e MQTT
#define WIFI_SSID          "NOME_DA_REDE"                 
#define WIFI_SENHA         "SENHA_DA_REDE"
#define MQTT_BROKER        "mqtt://192.168.0.10:1883"     // IP do PC com nodered

// tipos
typedef enum { ST_AGUARDANDO, ST_CREDITO, ST_LIBERANDO, ST_RETIRADA, ST_MANUTENCAO } vm_estado_t; // os 5 estados da maquina no geral
typedef enum { EV_BT1, EV_BT2, EV_SELECAO, EV_MODO } vm_evento_tipo_t; // tipos de eventos vindos na fila
typedef enum { SOM_TECLA, SOM_MOEDA, SOM_VENDA, SOM_RETIRADA, SOM_DEVOLUCAO,
               SOM_MANUTENCAO, SOM_ERRO } vm_som_t; // sons para o buzzer

//mensagem para a fila
typedef struct {
    vm_evento_tipo_t tipo;
    int valor;
} vm_evento_t;

//descreve um produto
typedef struct {
    char     nome[14];
    uint16_t preco; //em centavos!
    uint8_t  estoque;
} produto_t;

//variaveis compartilhadas
extern produto_t produtos[NUM_PRODUTOS];
extern int  temperatura, umidade; //última leitura do DHT11 (-1 = falha)
extern bool refrigerando;         //relé da refrigeração ligado?

//prototipos
void vm_init(void);
bool vm_ler_evento(vm_evento_t *ev, int timeout_ms);
void vm_salvar(void);
void vm_liberar_produto(int sel, int credito);
void vm_clima(void);
void vm_leds(vm_estado_t estado);
void vm_som(vm_som_t som);
void vm_msg(const char *fmt, ...);
void vm_tela(int sel, int credito, vm_estado_t estado);

/* rede.c */
void vm_rede_init(void);
void vm_publicar_status(int sel, int credito, vm_estado_t estado);
void vm_publicar_venda(int sel);

#endif

#ifndef grusemb_h
#define grusemb_h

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

// Tasks do FreeRTOS: core, prioridade (maior numero = mais importante) e pilha
// core 0 (PRO_CPU): so rede -> wifi, tcp/ip e mqtt do esp-idf + a task_rede
// core 1 (APP_CPU): a maquina de vendas -> botoes, potenciometro e maquina de estados
#define CORE_REDE          0
#define CORE_APP           1
#define PRIO_BOTOES        5             // a mais alta: um clique nunca pode esperar
#define PRIO_POT           3             // potenciometro e chave SW2 (leitura a cada 100 ms)
#define PRIO_MAQUINA       2             // maquina de estados, tela e sons
#define PRIO_REDE          2             // monta e publica os JSON no mqtt
#define PILHA_BOTOES       2048
#define PILHA_POT          2048
#define PILHA_MAQUINA      4096          // maior: printf, vsnprintf e desenho da tela
#define PILHA_REDE         4096          // maior: monta o JSON e chama o wifi/mqtt

// Wifi e MQTT
#define WIFI_SSID          "S25 FE de João"                 
#define WIFI_SENHA         "abelha123"
#define MQTT_BROKER        "mqtt://10.181.159.46:1883"     // IP do PC com nodered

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
extern produto_t produtos[NUM_PRODUTOS]; //definido no grusemb.c

//funcoes gerais (grusemb.c)
void vm_init(void); //configura todo o hardware (chama o init de cada modulo)
void vm_configurar_pino(gpio_num_t pino, gpio_mode_t modo, gpio_int_type_t intr); //ajuda a configurar 1 pino

#endif

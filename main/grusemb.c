/* ==========================================================================
 * grusemb.c - parte geral da maquina de vendas
 *
 * O codigo foi dividido em modulos (cada .c com o seu .h):
 *   grusemb   -> configuracoes, tipos, lista de produtos e vm_init()
 *   memoria   -> NVS: guarda estoque e precos na flash
 *   entradas  -> botoes (interrupcao + fila com prioridade), potenciometro e chave SW2
 *   saidas    -> LEDs e buzzer
 *   clima     -> DHT11 e rele da refrigeracao
 *   display   -> OLED: fonte, desenho e telas
 *   rede      -> Wi-Fi e MQTT, numa task presa no core 0
 *   main      -> app_main() cria as tasks e a maquina de estados roda no core 1
 * ========================================================================== */
#include "grusemb.h"

#include <stdio.h>      // printf
#include "saidas.h"
#include "clima.h"
#include "display.h"
#include "entradas.h"

//produtos (valores de fabrica; se tiver algo salvo na NVS, a memoria carrega por cima)
produto_t produtos[NUM_PRODUTOS] = {
    {"Agua 500ml", 300, 8}, {"Refrigerante", 600, 8}, {"Suco",         550, 8},
    {"Cha gelado", 500, 8}, {"Energetico",   900, 6}, {"Chocolate",    450, 8},
    {"Salgadinho", 500, 8}, {"Biscoito",     350, 8}, {"Barra cereal", 250, 8},
};

//funcao auxiliar para setar GPIO (usada por todos os modulos)
void vm_configurar_pino(gpio_num_t pino, gpio_mode_t modo, gpio_int_type_t intr)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << pino), //pino de fato
        .mode = modo, //entrada ou saida
        .pull_up_en = GPIO_PULLUP_DISABLE, //placa já tem
        .pull_down_en = GPIO_PULLDOWN_DISABLE,   //placa já tem
        .intr_type = intr //se o pino tem interrupcao
    };
    gpio_config(&io_conf);
}

// configura todo o hardware. é chamada pela task da maquina, que roda no core 1,
// entao as interrupcoes dos botoes tambem ficam no core 1 (longe do wifi)
void vm_init(void)
{
    vm_saidas_init();    // LEDs apagados primeiro, pra nao acender no boot
    vm_clima_init();     // DHT11 e rele
    vm_display_init();   // OLED
    vm_entradas_init();  // filas, interrupcao dos botoes e tasks de entrada

    printf("\n=== MAQUINA DE VENDAS - GRUSEMB ===\n"
           "POT: escolhe o produto | BT1: moeda R$ 1,00 | BT2: comprar\n"
           "SW2: manutencao (BT1 repoe, BT2 muda o preco)\n");
}

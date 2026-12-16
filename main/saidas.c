/* saidas.c - LEDs e buzzer */
#include "grusemb.h"
#include "saidas.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"   // vTaskDelay

void vm_saidas_init(void)
{
    // os LEDs comecam em nivel alto (apagados) pra nao acender no boot
    gpio_set_level(LED_VERMELHO_GPIO, 1);
    gpio_set_level(LED_AMARELO_GPIO, 1);
    gpio_set_level(LED_VERDE_GPIO, 1);
    vm_configurar_pino(LED_VERMELHO_GPIO, GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE); //saidas sem interrupcao
    vm_configurar_pino(LED_AMARELO_GPIO,  GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    vm_configurar_pino(LED_VERDE_GPIO,    GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    vm_configurar_pino(BUZ_GPIO,          GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
}

static void led(gpio_num_t pino, bool aceso)
{
    gpio_set_level(pino, !aceso);                // LED aceso em nivel baixo, por isso o !
}

// cada estado acende os leds de um jeito
void vm_leds(vm_estado_t estado)
{
    led(LED_VERDE_GPIO,    estado == ST_AGUARDANDO || estado == ST_LIBERANDO || estado == ST_RETIRADA);
    led(LED_AMARELO_GPIO,  estado == ST_CREDITO || estado == ST_MANUTENCAO);
    led(LED_VERMELHO_GPIO, estado == ST_MANUTENCAO);
}

// buzzer ativo: liga, espera, desliga, espera
static void bip(int vezes, int ms)
{
    for (int i = 0; i < vezes; i++) {
        gpio_set_level(BUZ_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(ms)); //trava a maquina nesse tempo (os botoes continuam sendo guardados na fila)
        gpio_set_level(BUZ_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

// cada som é diferente pela quantidade e duracao dos bipes
void vm_som(vm_som_t som)
{
    switch (som) {
        case SOM_TECLA:      bip(1, 30);  break;
        case SOM_MOEDA:      bip(1, 120); break;
        case SOM_VENDA:      bip(2, 150); break;
        case SOM_RETIRADA:   bip(1, 500); break;
        case SOM_DEVOLUCAO:  bip(3, 200); break;
        case SOM_MANUTENCAO: bip(2, 400); break;
        case SOM_ERRO: //erro ainda pisca o vermelho
            led(LED_VERMELHO_GPIO, true);
            bip(4, 60);
            led(LED_VERMELHO_GPIO, false);
            break;
    }
}

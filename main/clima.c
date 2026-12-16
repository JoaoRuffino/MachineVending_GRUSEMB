/* clima.c - DHT11 (temperatura e umidade) e rele da refrigeracao */
#include "grusemb.h"
#include "clima.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"   // vTaskDelay
#include "esp_timer.h"       // relógio em microssegundos
#include "esp_rom_sys.h"     // esp_rom_delay_us (espera curta do DHT11)

int temperatura = -1, umidade = -1; //ultima leitura do dht11
bool refrigerando = false; //estado do relé

void vm_clima_init(void)
{
    vm_configurar_pino(RELE_GPIO, GPIO_MODE_OUTPUT, GPIO_INTR_DISABLE);
    vm_configurar_pino(DHT_GPIO, GPIO_MODE_INPUT_OUTPUT_OD, GPIO_INTR_DISABLE); //dht 
    gpio_set_level(DHT_GPIO, 1); //fio solto = repouso
}

// fica esperando enquanto o pino estiver no nivel dado. devolve quanto tempo durou (us) ou -1 se passou do limite
static int esperar(int nivel, int limite_us)
{
    int64_t t0 = esp_timer_get_time();
    while (gpio_get_level(DHT_GPIO) == nivel)
        if (esp_timer_get_time() - t0 > limite_us) return -1; //sensor nao respondeu
    return esp_timer_get_time() - t0;
}

// le o dht11 e liga/desliga o rele
void vm_clima(void)
{
    static portMUX_TYPE trava = portMUX_INITIALIZER_UNLOCKED;
    uint8_t d[5] = {0}; // 5 bytes: umidade, umid. decimal, temperatura, temp. decimal, checksum
    bool ok = true;

    gpio_set_level(DHT_GPIO, 0);                 // sinal de inicio: 20 ms em baixo
    vTaskDelay(pdMS_TO_TICKS(20));
    portENTER_CRITICAL(&trava);                  // tempo critico: sem interrupcoes ate terminar
    gpio_set_level(DHT_GPIO, 1); //solta o fio, agora o sensor responde
    esp_rom_delay_us(30);
    if (esperar(1, 100) < 0 || esperar(0, 100) < 0 || esperar(1, 100) < 0) ok = false; //resposta do sensor
    for (int i = 0; ok && i < 40; i++) {         // 40 bits: pulso longo = 1, curto = 0
        int alto;
        if (esperar(0, 80) < 0 || (alto = esperar(1, 100)) < 0) ok = false;
        else d[i / 8] = (d[i / 8] << 1) | (alto > 45); //mais de 45us em alto = bit 1
    }
    portEXIT_CRITICAL(&trava);

    if (ok && d[4] == (uint8_t)(d[0] + d[1] + d[2] + d[3])) { //checksum bate? leitura boa
        umidade = d[0];
        temperatura = d[2];
        // histerese: entre 24 e 26 o rele fica como esta (nao fica estalando)
        if (temperatura > SETPOINT_C + HISTERESE_C) refrigerando = true;
        else if (temperatura < SETPOINT_C - HISTERESE_C) refrigerando = false;
    } else {
        temperatura = -1;                        // falha: desliga o rele por seguranca
        refrigerando = false;
    }
    gpio_set_level(RELE_GPIO, refrigerando); //aciona o rele de fato
}

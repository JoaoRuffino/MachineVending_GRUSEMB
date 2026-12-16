/* ==========================================================================
 * entradas.c - botoes, potenciometro e chave SW2
 *
 * Caminho de um clique:
 *   botao -> isr_botao (interrupcao, so anota o clique)
 *         -> fila_botoes -> task_botoes (prioridade mais alta: faz o debounce)
 *         -> fila_alta ---------------------------------------\
 *   potenciometro/SW2 -> task_potenciometro -> fila_baixa -----+-> vm_ler_evento() -> maquina
 *
 * A maquina sempre esvazia a fila_alta (botoes) antes da fila_baixa.
 * O semaforo "tem_evento" conta quantos eventos existem nas duas filas,
 * assim a maquina dorme ate chegar algo (sem gastar processador).
 * ========================================================================== */
#include "grusemb.h"
#include "entradas.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"      // tarefas, vTaskDelay
#include "freertos/queue.h"     // filas
#include "freertos/semphr.h"    // semaforo contador
#include "esp_attr.h"           // IRAM_ATTR (função da interrupção na RAM)
#include "esp_timer.h"          // relógio em microssegundos
#include "esp_adc/adc_oneshot.h" // leitura do potenciômetro

#define TAM_FILA_BOTOES 20      // cliques crus (com trepidacao) que a interrupcao manda
#define TAM_FILA_ALTA   10      // eventos de botao ja validados
#define TAM_FILA_BAIXA  10      // eventos do potenciometro e da chave

typedef struct {
    int id;          // 0 = BT1, 1 = BT2
    int64_t quando;  // hora do clique em us
} clique_t;

static QueueHandle_t fila_botoes;   //interrupcao -> task_botoes
static QueueHandle_t fila_alta;     //task_botoes -> maquina (prioridade alta)
static QueueHandle_t fila_baixa;    //task_potenciometro -> maquina (prioridade baixa)
static SemaphoreHandle_t tem_evento; //conta quantos eventos tem nas filas alta + baixa
static adc_oneshot_unit_handle_t adc; //conversor do potenciometro

// coloca o evento na fila e avisa a maquina (so avisa se coube na fila)
static void enviar(QueueHandle_t fila, vm_evento_t ev)
{
    if (xQueueSend(fila, &ev, 0) == pdTRUE) xSemaphoreGive(tem_evento);
}

// interrupcao do botao: so anota qual botao e a hora, e sai rapido
static void IRAM_ATTR isr_botao(void *arg)
{
    clique_t c = { (int)arg, esp_timer_get_time() };
    BaseType_t acordou_task = pdFALSE;
    xQueueSendFromISR(fila_botoes, &c, &acordou_task); //poe o clique na fila dos botoes
    if (acordou_task) portYIELD_FROM_ISR(); //a task_botoes tem prioridade maior: troca pra ela na hora
}

// task de maior prioridade: tira os cliques da fila, faz o debounce e manda pra fila alta
static void task_botoes(void *arg)
{
    int64_t ultimo_bt[2] = { 0, 0 }; //quando cada botao respondeu pela ultima vez
    clique_t c;
    while (1) {
        xQueueReceive(fila_botoes, &c, portMAX_DELAY); //dorme ate a interrupcao mandar um clique
        if (c.quando - ultimo_bt[c.id] < DEBOUNCE_US) continue; //menos de 0,2s do ultimo toque = trepidacao, ignora
        ultimo_bt[c.id] = c.quando; //toque valido, guarda a hora
        vm_evento_t ev = { c.id == 0 ? EV_BT1 : EV_BT2, 0 };
        enviar(fila_alta, ev);
    }
}

// le o potenciometro (9 faixas = A1..C3) e a chave SW2 a cada 100 ms
static void task_potenciometro(void *arg)
{
    int sel = -1, modo = -1; // -1 pra primeira leitura sempre mandar evento
    while (1) {
        int soma = 0, v;
        for (int i = 0; i < 8; i++) { //le 8 vezes pra fazer media
            adc_oneshot_read(adc, POT_ADC_CH, &v); // v vai de 0 a 4095
            soma += v;
        }
        int s = (soma / 8) * NUM_PRODUTOS / 4096; //media e divide a faixa em 9 secoes iguais
        if (s != sel) { //só dispara se secao mudou
            sel = s;
            enviar(fila_baixa, (vm_evento_t){ EV_SELECAO, sel });
        }
        int m = gpio_get_level(SW2_GPIO); // 1 = chave ligada, 0 = desligada
        if (m != modo) { //detecta se está em modo manutencao por polling
            modo = m;
            enviar(fila_baixa, (vm_evento_t){ EV_MODO, modo });
        }
        vTaskDelay(pdMS_TO_TICKS(100)); //espera 100ms e repete
    }
}

void vm_entradas_init(void)
{
    vm_configurar_pino(BT1_GPIO, GPIO_MODE_INPUT, GPIO_INTR_POSEDGE); //interrupcao na borda de subida (0 -> 1 = apertou)
    vm_configurar_pino(BT2_GPIO, GPIO_MODE_INPUT, GPIO_INTR_POSEDGE);
    vm_configurar_pino(SW2_GPIO, GPIO_MODE_INPUT, GPIO_INTR_DISABLE); //lida por polling na task

    // ADC do potenciometro
    adc_oneshot_unit_init_cfg_t unidade = { .unit_id = ADC_UNIT_1 }; //adc 1 (o adc 2 nao funciona junto com o wifi)
    adc_oneshot_new_unit(&unidade, &adc);
    adc_oneshot_chan_cfg_t ch = { .bitwidth = ADC_BITWIDTH_12, .atten = ADC_ATTEN_DB_12 }; //12 bits = 0 a 4095
    adc_oneshot_config_channel(adc, POT_ADC_CH, &ch);

    // filas e semaforo
    fila_botoes = xQueueCreate(TAM_FILA_BOTOES, sizeof(clique_t));
    fila_alta   = xQueueCreate(TAM_FILA_ALTA, sizeof(vm_evento_t));
    fila_baixa  = xQueueCreate(TAM_FILA_BAIXA, sizeof(vm_evento_t));
    tem_evento  = xSemaphoreCreateCounting(TAM_FILA_ALTA + TAM_FILA_BAIXA, 0); //comeca em 0 (nenhum evento)

    // interrupcoes (instaladas pela task da maquina, entao rodam no core 1)
    gpio_install_isr_service(0); //liga o servico de interrupcao dos pinos
    gpio_isr_handler_add(BT1_GPIO, isr_botao, (void *)0); //mesma funcao pros 2 botoes, o numero diz qual
    gpio_isr_handler_add(BT2_GPIO, isr_botao, (void *)1);

    // tasks de entrada, presas no core 1 junto com a maquina
    // parametros: funcao, nome, pilha, parametro, prioridade, handle, core
    xTaskCreatePinnedToCore(task_botoes, "task_botoes", PILHA_BOTOES, NULL, PRIO_BOTOES, NULL, CORE_APP);
    xTaskCreatePinnedToCore(task_potenciometro, "task_pot", PILHA_POT, NULL, PRIO_POT, NULL, CORE_APP);
}

// espera um evento ate timeout_ms. true = chegou
bool vm_ler_evento(vm_evento_t *ev, int timeout_ms)
{
    if (xSemaphoreTake(tem_evento, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return false; //nada chegou no tempo
    if (xQueueReceive(fila_alta, ev, 0) == pdTRUE) return true; //botao sempre primeiro
    return xQueueReceive(fila_baixa, ev, 0) == pdTRUE;          //depois potenciometro/chave
}

/* ==========================================================================
 * main.c - MachineVending_GRUSEMB
 * Máquina de estados da máquina de vendas (ESP-IDF + FreeRTOS)
 *
 *   ST_AGUARDANDO --BT1--> ST_CREDITO --BT2--> ST_LIBERANDO --> ST_RETIRADA
 *         ^                    |                                    |
 *         +--- 30 s sem uso ---+------------- 5 s (porta fecha) ----+
 *   SW2 ligada (qualquer estado) -> ST_MANUTENCAO
 * ========================================================================== */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "grusemb.h"

void app_main(void)
{
    vm_estado_t estado = ST_AGUARDANDO;
    vm_evento_t ev;
    int sel = 0, credito = 0;
    TickType_t ultimo_uso = xTaskGetTickCount();
    TickType_t inicio_retirada = 0;

    vm_init();

    while (1) {
        bool chegou = vm_ler_evento(&ev, estado == ST_LIBERANDO ? 0 : estado == ST_RETIRADA ? 100 : 500);
        if (chegou) ultimo_uso = xTaskGetTickCount();

        /* Eventos válidos em qualquer estado */
        if (chegou && ev.tipo == EV_SELECAO) {
            sel = ev.valor;
            vm_som(SOM_SELECAO);
            vm_mostrar(sel, credito, estado);
        }
        if (chegou && ev.tipo == EV_MODO) {
            if ((ev.valor != 0) != (estado == ST_MANUTENCAO))
                vm_som(SOM_MANUTENCAO);                       /* só quando muda de modo */
            if (ev.valor) {
                if (credito > 0) {
                    vm_valor(">> Credito devolvido:", credito); printf("\n");
                    vm_aviso("Credito devolvido\nR$ %d,%02d", credito / 100, credito % 100);
                    vm_som(SOM_DEVOLUCAO);
                }
                credito = 0;
                estado = ST_MANUTENCAO;
                printf("\n=== MODO MANUTENCAO ===\n");
            } else {
                estado = ST_AGUARDANDO;
                printf("\n=== MODO VENDA ===\n");
            }
            vm_mostrar(sel, credito, estado);
        }

        /* Máquina de estados */
        switch (estado) {
            case ST_AGUARDANDO:
                if (chegou && ev.tipo == EV_BT1) {
                    credito += VALOR_MOEDA;
                    vm_som(SOM_MOEDA);
                    estado = ST_CREDITO;
                    vm_mostrar(sel, credito, estado);
                } else if (chegou && ev.tipo == EV_BT2) {
                    printf(">> Insira uma moeda (BT1) antes de comprar.\n");
                    vm_aviso("Insira uma moeda\n(BT1) antes");
                    vm_som(SOM_ERRO);
                }
                break;

            case ST_CREDITO:
                if (chegou && ev.tipo == EV_BT1) {
                    credito += VALOR_MOEDA;
                    vm_som(SOM_MOEDA);
                    vm_mostrar(sel, credito, estado);
                } else if (chegou && ev.tipo == EV_BT2) {
                    produto_t p = vm_produto(sel);
                    if (p.estoque == 0) {
                        printf(">> Produto esgotado. Escolha outro.\n");
                        vm_aviso("Produto esgotado\nEscolha outro");
                        vm_som(SOM_ERRO);
                    } else if (credito < p.preco) {
                        int falta = p.preco - credito;
                        vm_valor(">> Credito insuficiente. Faltam", falta);
                        printf("\n");
                        vm_aviso("Credito insuficiente\nFaltam R$ %d,%02d", falta / 100, falta % 100);
                        vm_som(SOM_ERRO);
                    } else {
                        estado = ST_LIBERANDO;
                    }
                } else if (xTaskGetTickCount() - ultimo_uso > pdMS_TO_TICKS(TEMPO_CREDITO_MS)) {
                    vm_valor("\n>> Tempo esgotado. Credito devolvido:", credito);
                    printf("\n");
                    vm_aviso("Tempo esgotado\nDevolvido R$ %d,%02d", credito / 100, credito % 100);
                    vm_som(SOM_DEVOLUCAO);
                    credito = 0;
                    estado = ST_AGUARDANDO;
                }
                break;

            case ST_LIBERANDO: {
                produto_t p = vm_produto(sel);
                vm_leds(estado);
                vm_tela(sel, credito, estado);              /* mostra "LIBERANDO" */
                printf(">> Liberando %s: motor girando a espiral...\n", p.nome);
                vm_liberar_produto();
                vm_vender(sel);
                credito -= p.preco;
                if (credito > 0) {
                    vm_valor(">> Retire seu troco:", credito); printf("\n");
                    vm_aviso("Retire seu troco\nR$ %d,%02d", credito / 100, credito % 100);
                }
                credito = 0;
                vm_som(SOM_VENDA);
                printf(">> Porta aberta: aguardando retirada do produto...\n");
                inicio_retirada = xTaskGetTickCount();
                estado = ST_RETIRADA;
                break;
            }

            case ST_RETIRADA:
                if (chegou && (ev.tipo == EV_BT1 || ev.tipo == EV_BT2)) {
                    printf(">> Aguarde a retirada do produto.\n");
                    vm_aviso("Aguarde a retirada\ndo produto");
                } else if (xTaskGetTickCount() - inicio_retirada >= pdMS_TO_TICKS(TEMPO_RETIRADA_MS)) {
                    printf(">> Produto retirado. Porta fechada.\n");
                    vm_som(SOM_RETIRADA);
                    printf(">> Obrigado! Aguardando nova compra.\n");
                    estado = ST_AGUARDANDO;
                    vm_mostrar(sel, credito, estado);
                }
                break;

            case ST_MANUTENCAO:
                if (chegou && ev.tipo == EV_BT1) {
                    if (vm_repor(sel, 1)) {
                        vm_som(SOM_TECLA);
                    } else {
                        vm_aviso("Estoque cheio\n(maximo %d)", ESTOQUE_MAX);
                        vm_som(SOM_ERRO);
                    }
                    vm_mostrar(sel, credito, estado);
                } else if (chegou && ev.tipo == EV_BT2) {
                    int preco = vm_produto(sel).preco + PRECO_PASSO;
                    vm_definir_preco(sel, preco > PRECO_MAX ? PRECO_MIN : preco);
                    vm_som(SOM_TECLA);
                    vm_mostrar(sel, credito, estado);
                }
                break;
        }
        vm_leds(estado);
        vm_tela(sel, credito, estado);
    }
}

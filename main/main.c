#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "grusemb.h"
#include "memoria.h"
#include "entradas.h"
#include "saidas.h"
#include "clima.h"
#include "display.h"
#include "rede.h"

#define AGORA_MS()  (xTaskGetTickCount() * portTICK_PERIOD_MS) //a quantos ms a placa está ligada.

// maquina de estados: roda presa no core 1, separada da rede (core 0)
static void task_maquina(void *arg)
{
    vm_estado_t estado = ST_AGUARDANDO;
    vm_evento_t ev;
    int sel = 0, credito = 0;  //sel => produto escolhido pelo potenciometro e credito o dinheiro inserido
    uint32_t ultimo_uso = 0, inicio_retirada = 0, ultimo_clima = 0;  //tempo em que algo aconteceu

    vm_init(); //configura o hardware daqui (core 1): as interrupcoes dos botoes ficam no core 1
    vm_msg("Insira uma moeda");

    while (1) {
        bool chegou = vm_ler_evento(&ev, 200); //espera chegar um evento
        if (chegou) ultimo_uso = AGORA_MS();

        //Temperatura e refrigeracao a cada 2s e envio do estado ao node-red
        if (AGORA_MS() - ultimo_clima > 2000) {
            vm_clima();
            vm_publicar_status(sel, credito, estado);
            ultimo_clima = AGORA_MS();
        }

        // potenciômetro muda de produto.
        if (chegou && ev.tipo == EV_SELECAO) {
            sel = ev.valor;
            printf("[%c%d] %s  R$ %d,%02d  estoque %d\n", 'A' + sel / 3, sel % 3 + 1,
                   produtos[sel].nome, produtos[sel].preco / 100, produtos[sel].preco % 100,
                   produtos[sel].estoque); //printa no serial
        }
        //modo manutencao pelo botao com retencao
        if (chegou && ev.tipo == EV_MODO) {
            if (ev.valor && estado != ST_MANUTENCAO) {
                if (credito > 0) vm_msg("Credito devolvido: R$ %d,%02d", credito / 100, credito % 100);
                else vm_msg("MODO MANUTENCAO");
                credito = 0;
                estado = ST_MANUTENCAO;
                vm_som(SOM_MANUTENCAO);
            } else if (!ev.valor && estado == ST_MANUTENCAO) {
                vm_msg("MODO VENDA");
                estado = ST_AGUARDANDO;
                vm_som(SOM_MANUTENCAO);
            }
        }
        //maquina de estados
        switch (estado) {
            //adiciona credito
            case ST_AGUARDANDO:
                if (chegou && ev.tipo == EV_BT1) {
                    credito += VALOR_MOEDA;
                    vm_msg("Credito: R$ %d,%02d", credito / 100, credito % 100);
                    vm_som(SOM_MOEDA);
                    estado = ST_CREDITO;
                } else if (chegou && ev.tipo == EV_BT2) {
                    vm_msg("Insira uma moeda antes");
                    vm_som(SOM_ERRO);
                }
                break;
            //já com credito
            case ST_CREDITO:
                if (chegou && ev.tipo == EV_BT1) {
                    credito += VALOR_MOEDA;
                    vm_msg("Credito: R$ %d,%02d", credito / 100, credito % 100);
                    vm_som(SOM_MOEDA);
                } else if (chegou && ev.tipo == EV_BT2) {
                    produto_t p = produtos[sel];
                    if (p.estoque == 0) { //verifica estoque
                        vm_msg("Produto esgotado");
                        vm_som(SOM_ERRO);
                    } else if (credito < p.preco) { //verifica quantidade de creditos 
                        vm_msg("Faltam R$ %d,%02d", (p.preco - credito) / 100, (p.preco - credito) % 100);
                        vm_som(SOM_ERRO);
                    } else {
                        estado = ST_LIBERANDO;
                    }
                } else if (AGORA_MS() - ultimo_uso > TEMPO_CREDITO_MS) {  //devolve o credito se nada acontecer
                    vm_msg("Tempo esgotado. Devolvido R$ %d,%02d", credito / 100, credito % 100);
                    vm_som(SOM_DEVOLUCAO);
                    credito = 0;
                    estado = ST_AGUARDANDO;
                }
                break;

            case ST_LIBERANDO:
                vm_leds(estado); //acende verde
                vm_msg("Liberando %s", produtos[sel].nome);
                vm_liberar_produto(sel, credito); //barra liberando
                produtos[sel].estoque--;
                vm_salvar(); //grava o estoque novo na memória NVS
                vm_publicar_venda(sel); //avisa o node-red
                credito -= produtos[sel].preco;
                if (credito > 0) vm_msg("Porta aberta. Troco: R$ %d,%02d", credito / 100, credito % 100);
                else vm_msg("Porta aberta. Retire o produto");
                credito = 0;
                vm_som(SOM_VENDA);
                inicio_retirada = AGORA_MS();
                estado = ST_RETIRADA;
                break;

            case ST_RETIRADA:
                if (AGORA_MS() - inicio_retirada > TEMPO_RETIRADA_MS) { //espera o tempo de retirada
                    vm_msg("Porta fechada. Obrigado!");
                    vm_som(SOM_RETIRADA);
                    estado = ST_AGUARDANDO;
                }
                break;

            case ST_MANUTENCAO:
                if (chegou && ev.tipo == EV_BT1) {
                    if (produtos[sel].estoque < ESTOQUE_MAX) { //repoe produto
                        produtos[sel].estoque++;
                        vm_salvar();
                        vm_msg("Estoque: %d", produtos[sel].estoque);
                        vm_som(SOM_TECLA);
                    } else {
                        vm_msg("Estoque cheio");
                        vm_som(SOM_ERRO);
                    }
                } else if (chegou && ev.tipo == EV_BT2) { //aumenta o preço do produto
                    produtos[sel].preco += PRECO_PASSO;
                    if (produtos[sel].preco > PRECO_MAX) produtos[sel].preco = PRECO_MIN; //loop de preço
                    vm_salvar();
                    vm_msg("Novo preco: R$ %d,%02d", produtos[sel].preco / 100, produtos[sel].preco % 100);
                    vm_som(SOM_TECLA);
                }
                break;
        }

        vm_leds(estado); //acende o led pelo estado
        vm_tela(sel, credito, estado);
    }
}

// app_main so prepara a memoria e cria as tasks principais, depois termina
void app_main(void)
{
    vm_memoria_init(); //NVS primeiro: o wifi tambem precisa dela
    vm_rede_init();    //task_rede no core 0 (wifi + mqtt)
    // parametros: funcao, nome, pilha, parametro, prioridade, handle, core
    xTaskCreatePinnedToCore(task_maquina, "task_maquina", PILHA_MAQUINA, NULL, PRIO_MAQUINA, NULL, CORE_APP);
}

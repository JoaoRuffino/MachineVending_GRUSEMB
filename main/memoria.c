/* memoria.c - NVS: estoque e precos continuam salvos depois de desligar */
#include "grusemb.h"
#include "memoria.h"

#include <stdio.h>      // printf
#include "nvs_flash.h"  // memória que não apaga

static nvs_handle_t nvs; //memoria flash

// precisa rodar antes do wifi, porque o wifi tambem usa a NVS
void vm_memoria_init(void)
{
    if (nvs_flash_init() != ESP_OK) { //se a memoria tiver problema apaga e comeca de novo
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_open("vending", NVS_READWRITE, &nvs); //abre a area "vending" pra ler e escrever
    size_t tam = sizeof(produtos);
    if (nvs_get_blob(nvs, "produtos", produtos, &tam) == ESP_OK) //tem coisa salva? carrega por cima dos valores de fabrica
        printf("[NVS] Estoque restaurado\n");
    else
        vm_salvar(); //primeira vez: salva os valores de fabrica
}

// grava o vetor de produtos inteiro na flash
void vm_salvar(void)
{
    nvs_set_blob(nvs, "produtos", produtos, sizeof(produtos));
    nvs_commit(nvs); //sem o commit nao grava de verdade
}

#ifndef memoria_h
#define memoria_h

// NVS: memoria flash que nao apaga quando desliga
void vm_memoria_init(void); //inicia a NVS e carrega os produtos salvos
void vm_salvar(void);       //grava o vetor de produtos inteiro na flash

#endif

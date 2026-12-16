#ifndef rede_h
#define rede_h

#include "grusemb.h"

void vm_rede_init(void); //cria a fila da rede e a task_rede no core 0 (ela liga o wifi e o mqtt)

// as duas so copiam os dados para a fila_rede e voltam na hora;
// quem monta o JSON e publica é a task_rede, no core 0
void vm_publicar_status(int sel, int credito, vm_estado_t estado);
void vm_publicar_venda(int sel);

#endif

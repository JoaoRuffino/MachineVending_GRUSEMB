/* ==========================================================================
 * rede.c - Wi-Fi + MQTT: envia o estado da máquina de vendas para o Node-RED
 *
 * Todo o processamento de rede fica no core 0:
 *   - a task_rede (criada aqui com xTaskCreatePinnedToCore no CORE_REDE)
 *   - as tasks internas do esp-idf: wifi, tcp/ip (lwip), mqtt e eventos
 *     (fixadas no core 0 pelo sdkconfig)
 * A maquina (core 1) so coloca uma copia dos dados na fila_rede e segue.
 *
 * Tópicos publicados:
 *   grusemb/vending/status  -> JSON com estado, produto, crédito, clima e estoque
 *   grusemb/vending/venda   -> JSON de cada venda (produto, nome, preço)
 *   grusemb/vending/online  -> "online" / "offline" (last will: o broker avisa
 *                              sozinho se o ESP32 cair)
 * ========================================================================== */
#include "grusemb.h"
#include "rede.h"
#include "clima.h"        // temperatura, umidade, refrigerando

#include <stdio.h>        // printf
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_wifi.h"     // wifi do esp
#include "esp_event.h"    // eventos (conectou, caiu, pegou IP...)
#include "esp_netif.h"    // parte de rede/IP
#include "mqtt_client.h"  // cliente mqtt

#define TAM_FILA_REDE 5

// mensagem que a maquina manda pra task_rede: uma "foto" dos dados naquele instante
typedef enum { MSG_STATUS, MSG_VENDA } msg_tipo_t;
typedef struct {
    msg_tipo_t  tipo;
    vm_estado_t estado;
    int         sel, credito, temperatura, umidade;
    bool        refrigerando;
    produto_t   produto;                 // copia do produto escolhido (ou vendido)
    uint8_t     estoque[NUM_PRODUTOS];   // copia do estoque dos 9 produtos
} msg_rede_t;

static QueueHandle_t fila_rede; //maquina (core 1) -> task_rede (core 0)
static esp_mqtt_client_handle_t mqtt; //handle do cliente mqtt
static volatile bool mqtt_conectado = false; //so publica se estiver conectado. volatile pq outra tarefa (a do mqtt) muda ela
static const char *NOME_ESTADO[] = { "AGUARDANDO", "CREDITO", "LIBERANDO", "RETIRADA", "MANUTENCAO" }; //nome de cada estado pro json, na mesma ordem do enum

// eventos do wifi: conecta, reconecta se cair e liga o mqtt quando pegar IP
// quem chama essa funcao é o proprio esp-idf quando algo acontece no wifi
static void ao_wifi(void *arg, esp_event_base_t base, int32_t id, void *dados)
{
    static bool mqtt_iniciado = false; //static: guarda o valor entre uma chamada e outra

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) { //wifi ligou, tenta conectar na rede
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) { //caiu ou nao achou a rede
        printf("[WIFI] Sem conexao, tentando de novo...\n");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) { //conectou e o roteador deu um IP
        ip_event_got_ip_t *ev = dados;
        printf("[WIFI] Conectado, IP " IPSTR "\n", IP2STR(&ev->ip_info.ip));
        if (!mqtt_iniciado) { //so na primeira vez
            esp_mqtt_client_start(mqtt);          // depois o mqtt reconecta sozinho
            mqtt_iniciado = true;
        }
    }
}

// eventos do mqtt: so precisamos saber se esta conectado ou nao
static void ao_mqtt(void *arg, esp_event_base_t base, int32_t id, void *dados)
{
    if (id == MQTT_EVENT_CONNECTED) {
        mqtt_conectado = true;
        esp_mqtt_client_publish(mqtt, "grusemb/vending/online", "online", 0, 1, 1); //avisa que ta online. qos 1, retain 1 (broker guarda a ultima msg)
        printf("[MQTT] Conectado ao broker\n");
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        mqtt_conectado = false;
        printf("[MQTT] Desconectado\n");
    }
}

// liga o wifi e prepara o mqtt (roda dentro da task_rede, ou seja, no core 0)
static void iniciar_wifi_mqtt(void)
{
    // wifi no modo estacao (cliente da rede, igual celular). a NVS ja foi iniciada no app_main
    esp_netif_init(); //prepara a parte de IP
    esp_event_loop_create_default(); //cria o "laco de eventos" que chama ao_wifi e ao_mqtt (roda no core 0)
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT(); //configuracao padrao do wifi
    esp_wifi_init(&cfg);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, ao_wifi, NULL); //qualquer evento de wifi chama ao_wifi
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ao_wifi, NULL); //quando pegar IP tambem

    wifi_config_t wifi = { .sta = { .ssid = WIFI_SSID, .password = WIFI_SENHA } }; //nome e senha da rede (no grusemb.h)
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi);
    esp_wifi_start(); //liga o wifi. daqui pra frente é tudo por evento

    // cliente mqtt (so comeca a conectar quando o wifi pegar IP)
    esp_mqtt_client_config_t cfg_mqtt = {
        .broker.address.uri = MQTT_BROKER, //endereco do broker (IP do PC)
        .session.last_will = { .topic = "grusemb/vending/online", .msg = "offline", //last will: se o esp cair o broker publica "offline" sozinho
                               .qos = 1, .retain = 1 },
    };
    mqtt = esp_mqtt_client_init(&cfg_mqtt);
    esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, ao_mqtt, NULL); //eventos do mqtt chamam ao_mqtt
}

// estado completo da maquina em JSON
static void enviar_status(const msg_rede_t *m)
{
    char json[400];
    // monta o texto do json na mao com snprintf. as \" sao aspas dentro da string
    int n = snprintf(json, sizeof(json),
        "{\"estado\":\"%s\",\"produto\":\"%c%d\",\"nome\":\"%s\",\"preco\":%d.%02d,"
        "\"credito\":%d.%02d,\"temperatura\":%d,\"umidade\":%d,\"refrigerando\":%s,\"estoque\":[",
        NOME_ESTADO[m->estado], 'A' + m->sel / 3, m->sel % 3 + 1, m->produto.nome,
        m->produto.preco / 100, m->produto.preco % 100, m->credito / 100, m->credito % 100,
        m->temperatura, m->umidade, m->refrigerando ? "true" : "false");
    for (int i = 0; i < NUM_PRODUTOS; i++) //lista de estoque dos 9 produtos: [8,8,7,...]
        n += snprintf(json + n, sizeof(json) - n, "%d%s", m->estoque[i],
                      i < NUM_PRODUTOS - 1 ? "," : "]}"); //virgula entre os numeros, fecha no ultimo
    esp_mqtt_client_publish(mqtt, "grusemb/vending/status", json, 0, 0, 0); //qos 0: manda e nao confere (chega outro em 2s)
}

// uma venda concluida (qos 1: o broker confirma que recebeu, pra nao perder venda)
static void enviar_venda(const msg_rede_t *m)
{
    char json[100];
    snprintf(json, sizeof(json), "{\"produto\":\"%c%d\",\"nome\":\"%s\",\"preco\":%d.%02d}",
             'A' + m->sel / 3, m->sel % 3 + 1, m->produto.nome,
             m->produto.preco / 100, m->produto.preco % 100); //ex: {"produto":"A3","nome":"Suco","preco":5.50}
    esp_mqtt_client_publish(mqtt, "grusemb/vending/venda", json, 0, 1, 0);
}

// task da rede (core 0): liga o wifi e depois fica esperando mensagens da maquina pra publicar
static void task_rede(void *arg)
{
    iniciar_wifi_mqtt();
    msg_rede_t m;
    while (1) {
        xQueueReceive(fila_rede, &m, portMAX_DELAY); //dorme ate a maquina mandar algo
        if (!mqtt_conectado) continue; //sem conexao nao manda nada
        if (m.tipo == MSG_STATUS) enviar_status(&m);
        else enviar_venda(&m);
    }
}

void vm_rede_init(void)
{
    fila_rede = xQueueCreate(TAM_FILA_REDE, sizeof(msg_rede_t));
    xTaskCreatePinnedToCore(task_rede, "task_rede", PILHA_REDE, NULL, PRIO_REDE, NULL, CORE_REDE);
}

// copia os dados de agora pra mensagem (assim a task_rede nao le variaveis que a maquina esta mudando)
static void montar_msg(msg_rede_t *m, msg_tipo_t tipo, int sel, int credito, vm_estado_t estado)
{
    m->tipo = tipo;
    m->estado = estado;
    m->sel = sel;
    m->credito = credito;
    m->temperatura = temperatura;
    m->umidade = umidade;
    m->refrigerando = refrigerando;
    m->produto = produtos[sel];
    for (int i = 0; i < NUM_PRODUTOS; i++) m->estoque[i] = produtos[i].estoque;
}

// chamada pela maquina a cada 2 s
void vm_publicar_status(int sel, int credito, vm_estado_t estado)
{
    msg_rede_t m;
    montar_msg(&m, MSG_STATUS, sel, credito, estado);
    xQueueSend(fila_rede, &m, 0); //fila cheia? descarta (daqui 2 s vai outro status)
}

// chamada pela maquina quando uma venda termina
void vm_publicar_venda(int sel)
{
    msg_rede_t m;
    montar_msg(&m, MSG_VENDA, sel, 0, ST_LIBERANDO);
    xQueueSend(fila_rede, &m, pdMS_TO_TICKS(50)); //venda é importante: espera um pouco se a fila estiver cheia
}

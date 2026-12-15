/* ==========================================================================
 * rede.c - Wi-Fi + MQTT: envia o estado da máquina de vendas para o Node-RED
 *
 * Tópicos publicados:
 *   grusemb/vending/status  -> JSON com estado, produto, crédito, clima e estoque
 *   grusemb/vending/venda   -> JSON de cada venda (produto, nome, preço)
 *   grusemb/vending/online  -> "online" / "offline" (last will: o broker avisa
 *                              sozinho se o ESP32 cair)
 * ========================================================================== */
#include "grusemb.h"

#include <stdio.h>        // printf
#include "esp_wifi.h"     // wifi do esp
#include "esp_event.h"    // eventos (conectou, caiu, pegou IP...)
#include "esp_netif.h"    // parte de rede/IP
#include "mqtt_client.h"  // cliente mqtt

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

void vm_rede_init(void)
{
    // wifi no modo estacao (cliente da rede, igual celular). a NVS ja foi iniciada no vm_init()
    esp_netif_init(); //prepara a parte de IP
    esp_event_loop_create_default(); //cria o "laco de eventos" que chama ao_wifi e ao_mqtt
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

// estado completo da maquina em JSON (a main chama a cada 2s)
void vm_publicar_status(int sel, int credito, vm_estado_t estado)
{
    if (!mqtt_conectado) return; //sem conexao nao manda nada
    char json[400];
    produto_t p = produtos[sel];
    // monta o texto do json na mao com snprintf. as \" sao aspas dentro da string
    int n = snprintf(json, sizeof(json),
        "{\"estado\":\"%s\",\"produto\":\"%c%d\",\"nome\":\"%s\",\"preco\":%d.%02d,"
        "\"credito\":%d.%02d,\"temperatura\":%d,\"umidade\":%d,\"refrigerando\":%s,\"estoque\":[",
        NOME_ESTADO[estado], 'A' + sel / 3, sel % 3 + 1, p.nome, p.preco / 100, p.preco % 100,
        credito / 100, credito % 100, temperatura, umidade, refrigerando ? "true" : "false");
    for (int i = 0; i < NUM_PRODUTOS; i++) //lista de estoque dos 9 produtos: [8,8,7,...]
        n += snprintf(json + n, sizeof(json) - n, "%d%s", produtos[i].estoque,
                      i < NUM_PRODUTOS - 1 ? "," : "]}"); //virgula entre os numeros, fecha no ultimo
    esp_mqtt_client_publish(mqtt, "grusemb/vending/status", json, 0, 0, 0); //qos 0: manda e nao confere (chega outro em 2s)
}

// uma venda concluida (qos 1: o broker confirma que recebeu, pra nao perder venda)
void vm_publicar_venda(int sel)
{
    if (!mqtt_conectado) return;
    char json[100];
    produto_t p = produtos[sel];
    snprintf(json, sizeof(json), "{\"produto\":\"%c%d\",\"nome\":\"%s\",\"preco\":%d.%02d}",
             'A' + sel / 3, sel % 3 + 1, p.nome, p.preco / 100, p.preco % 100); //ex: {"produto":"A3","nome":"Suco","preco":5.50}
    esp_mqtt_client_publish(mqtt, "grusemb/vending/venda", json, 0, 1, 0);
}

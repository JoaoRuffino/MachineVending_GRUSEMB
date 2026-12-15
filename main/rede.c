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

#include <stdio.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "mqtt_client.h"

static esp_mqtt_client_handle_t mqtt;
static volatile bool mqtt_conectado = false;
static const char *NOME_ESTADO[] = { "AGUARDANDO", "CREDITO", "LIBERANDO", "RETIRADA", "MANUTENCAO" };

/* Eventos do Wi-Fi: conecta, reconecta se cair e inicia o MQTT ao pegar IP */
static void ao_wifi(void *arg, esp_event_base_t base, int32_t id, void *dados)
{
    static bool mqtt_iniciado = false;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        printf("[WIFI] Sem conexao, tentando de novo...\n");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = dados;
        printf("[WIFI] Conectado, IP " IPSTR "\n", IP2STR(&ev->ip_info.ip));
        if (!mqtt_iniciado) {
            esp_mqtt_client_start(mqtt);          /* depois reconecta sozinho */
            mqtt_iniciado = true;
        }
    }
}

/* Eventos do MQTT: só precisamos saber se está conectado */
static void ao_mqtt(void *arg, esp_event_base_t base, int32_t id, void *dados)
{
    if (id == MQTT_EVENT_CONNECTED) {
        mqtt_conectado = true;
        esp_mqtt_client_publish(mqtt, "grusemb/vending/online", "online", 0, 1, 1);
        printf("[MQTT] Conectado ao broker\n");
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        mqtt_conectado = false;
        printf("[MQTT] Desconectado\n");
    }
}

void vm_rede_init(void)
{
    /* Wi-Fi no modo estação (cliente da rede). A NVS já foi iniciada em vm_init(). */
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, ao_wifi, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ao_wifi, NULL);

    wifi_config_t wifi = { .sta = { .ssid = WIFI_SSID, .password = WIFI_SENHA } };
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi);
    esp_wifi_start();

    /* Cliente MQTT (só começa a conectar quando o Wi-Fi pegar IP) */
    esp_mqtt_client_config_t cfg_mqtt = {
        .broker.address.uri = MQTT_BROKER,
        .session.last_will = { .topic = "grusemb/vending/online", .msg = "offline",
                               .qos = 1, .retain = 1 },
    };
    mqtt = esp_mqtt_client_init(&cfg_mqtt);
    esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, ao_mqtt, NULL);
}

/* Estado completo da máquina em JSON (chamado a cada 2 s pelo main) */
void vm_publicar_status(int sel, int credito, vm_estado_t estado)
{
    if (!mqtt_conectado) return;
    char json[400];
    produto_t p = produtos[sel];
    int n = snprintf(json, sizeof(json),
        "{\"estado\":\"%s\",\"produto\":\"%c%d\",\"nome\":\"%s\",\"preco\":%d.%02d,"
        "\"credito\":%d.%02d,\"temperatura\":%d,\"umidade\":%d,\"refrigerando\":%s,\"estoque\":[",
        NOME_ESTADO[estado], 'A' + sel / 3, sel % 3 + 1, p.nome, p.preco / 100, p.preco % 100,
        credito / 100, credito % 100, temperatura, umidade, refrigerando ? "true" : "false");
    for (int i = 0; i < NUM_PRODUTOS; i++)
        n += snprintf(json + n, sizeof(json) - n, "%d%s", produtos[i].estoque,
                      i < NUM_PRODUTOS - 1 ? "," : "]}");
    esp_mqtt_client_publish(mqtt, "grusemb/vending/status", json, 0, 0, 0);
}

/* Uma venda concluída (QoS 1: o broker confirma o recebimento) */
void vm_publicar_venda(int sel)
{
    if (!mqtt_conectado) return;
    char json[100];
    produto_t p = produtos[sel];
    snprintf(json, sizeof(json), "{\"produto\":\"%c%d\",\"nome\":\"%s\",\"preco\":%d.%02d}",
             'A' + sel / 3, sel % 3 + 1, p.nome, p.preco / 100, p.preco % 100);
    esp_mqtt_client_publish(mqtt, "grusemb/vending/venda", json, 0, 1, 0);
}

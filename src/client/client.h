#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "agent/ports/transport_events.h"
#include "agent/ports/transport_port.h"
#include "client/transaction_sender.h"
#include "shared/egress_shaper.h"
#include "protocol/error_message.h"
#include "protocol/frame_message.h"
#include "protocol/hello_message.h"
#include "protocol/ifconfig_message.h"
#include "protocol/interface_name.h"
#include "protocol/list_message.h"
#include "protocol/subscribe_message.h"

#define CLIENT_ERROR_MALFORMED_REPLY 0xFFFE
#define CLIENT_ERROR_INTERFACE_NOT_FOUND 0xFFFF

typedef enum tclient_state_e {
    kCLIENT_DISCONNECTED = 0,
    kCLIENT_READY,
    kCLIENT_LISTING,
    kCLIENT_RESOLVING,
    kCLIENT_OPENING,
    kCLIENT_OPEN,
    kCLIENT_STATE_MAX,
} TCLIENT_STATE;

typedef enum tclient_send_result_e {
    kCLIENT_SEND_SENT = 0,
    kCLIENT_SEND_RATE_LIMITED,
    kCLIENT_SEND_FAILED,
    kCLIENT_SEND_LEASED,
    kCLIENT_SEND_NO_ROOM,
    kCLIENT_SEND_RESULT_MAX,
} TCLIENT_SEND_RESULT;

typedef struct {
    void *context;
    void (*on_list_reply)(void *context, const ListReplyMessage *reply);
    void (*on_open_result)(void *context, uint8_t status, uint8_t channel, uint32_t interface_id);
    void (*on_frame)(void *context, const FrameMessage *frame);
    void (*on_error)(void *context, uint16_t code, const char *detail);
    void (*on_disconnected)(void *context);
    void (*on_configure_reply)(void *context, const ConfigureReplyMessage *reply);
    void (*on_roster_report)(void *context, const TxnRosterReportMessage *report);
} ClientEvents;

typedef struct {
    TransportPort *hub;
    ClientEvents events;
    uint8_t state;
    uint8_t pending;
    bool connected;
    uint16_t list_offset;
    char interface_name[INTERFACE_NAME_NAMESPACED_SIZE];
    uint32_t interface_id;
    uint8_t open_flags;
    uint8_t channel;
    uint8_t filter_count;
    CanFilter filters[SUBSCRIBE_FILTERS_MAX];
    char name[HELLO_NAME_SIZE];
    bool configure_pending;
    ConfigureMessage configure_request;
    EgressShaper shaper;
    uint64_t frames_paced_dropped;
    bool interface_leased;
    TransactionSender transaction;
} Client;

void Client_Init(Client *self, TransportPort *hub, const ClientEvents *events);
void Client_SetName(Client *self, const char *name);
TransportEvents Client_TransportEvents(Client *self);
void Client_RequestList(Client *self, uint16_t offset);
void Client_OpenById(Client *self, uint32_t interface_id, uint8_t flags);
void Client_OpenByName(Client *self, const char *interface_name, uint8_t flags);
bool Client_Configure(Client *self, const char *interface_name, uint8_t op, const InterfaceSettings *settings);
void Client_SetFilters(Client *self, const CanFilter *filters, uint8_t count);
TCLIENT_SEND_RESULT Client_SendFrame(Client *self, FrameMessage *frame, uint64_t now_us);
uint64_t Client_FramesPacedDropped(const Client *self);
uint8_t Client_State(const Client *self);
uint8_t Client_Channel(const Client *self);
bool Client_InterfaceLeased(const Client *self);
bool Client_BeginTransaction(Client *self, TxnBeginMessage *begin);
bool Client_DefineRoster(Client *self, TxnRosterMessage *roster);
bool Client_DefineTemplate(Client *self, TxnTemplateMessage *template_message);
uint32_t Client_SendSteps(Client *self, const TxnStep *steps, uint32_t count, TTRANSACTION_OFFER *stopped_by);
TTRANSACTION_OFFER Client_EndTransaction(Client *self);
bool Client_FlushTransaction(Client *self);
void Client_AbortTransaction(Client *self);
const TransactionSender *Client_Transaction(const Client *self);

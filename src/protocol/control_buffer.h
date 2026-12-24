#pragma once

#include <assert.h>

#include "protocol/admin_message.h"
#include "protocol/error_message.h"
#include "protocol/frame_demand_message.h"
#include "protocol/frame_message.h"
#include "protocol/hello_message.h"
#include "protocol/ifconfig_message.h"
#include "protocol/interface_status_message.h"
#include "protocol/list_message.h"
#include "protocol/message_header.h"
#include "protocol/open_message.h"
#include "protocol/register_message.h"
#include "protocol/subscribe_message.h"
#include "protocol/txn_message.h"
#include "protocol/txn_steps_message.h"

#define SUBSCRIBE_WIRE_SIZE (MESSAGE_HEADER_SIZE + SUBSCRIBE_FIXED_FIELDS_SIZE + SUBSCRIBE_FILTERS_MAX * CAN_FILTER_SIZE)
#define FRAME_WIRE_SIZE (MESSAGE_HEADER_SIZE + FRAME_FIXED_FIELDS_SIZE + FRAME_PAYLOAD_MAX_FD)

#define CONTROL_MESSAGE_MAX_WIRE_SIZE (MESSAGE_HEADER_SIZE + INTERFACE_STATUS_BODY_SIZE)

static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + HELLO_BODY_SIZE, "HELLO exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + REGISTER_BODY_SIZE, "REGISTER exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + REGISTER_ACK_BODY_SIZE, "REGISTER_ACK exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ERROR_BODY_SIZE, "ERROR exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + OPEN_BODY_SIZE, "OPEN exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + OPEN_ACK_BODY_SIZE, "OPEN_ACK exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + CLOSE_BODY_SIZE, "CLOSE exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + LIST_BODY_SIZE, "LIST exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + IFCONFIG_BODY_SIZE, "IFCONFIG exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + IFCONFIG_REPLY_BODY_SIZE, "IFCONFIG_REPLY exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_BRIDGE_SET_BODY_SIZE, "ADMIN_BRIDGE_SET exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + FRAME_DEMAND_BODY_SIZE, "FRAME_DEMAND exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + CONFIGURE_BODY_SIZE, "CONFIGURE exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + CONFIGURE_REPLY_BODY_SIZE, "CONFIGURE_REPLY exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_PEERS_BODY_SIZE, "ADMIN_PEERS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_KICK_BODY_SIZE, "ADMIN_KICK exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_PINS_BODY_SIZE, "ADMIN_PINS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_FORGET_BODY_SIZE, "ADMIN_FORGET exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_PIN_ADD_BODY_SIZE, "ADMIN_PIN_ADD exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_ACL_SET_BODY_SIZE, "ADMIN_ACL_SET exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_ACL_REVOKE_BODY_SIZE, "ADMIN_ACL_REVOKE exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_ACL_LIST_BODY_SIZE, "ADMIN_ACL_LIST exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_KICK_PEER_BODY_SIZE, "ADMIN_KICK_PEER exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_AGENTS_BODY_SIZE, "ADMIN_AGENTS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_CLIENTS_BODY_SIZE, "ADMIN_CLIENTS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_INTERFACES_BODY_SIZE, "ADMIN_INTERFACES exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_REJECTED_BODY_SIZE, "ADMIN_REJECTED exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_BRIDGE_DELETE_BODY_SIZE, "ADMIN_BRIDGE_DELETE exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_BRIDGE_LIST_BODY_SIZE, "ADMIN_BRIDGE_LIST exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_GROUP_SET_BODY_SIZE, "ADMIN_GROUP_SET exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + ADMIN_GROUP_MEMBER_BODY_SIZE, "ADMIN_GROUP_JOIN exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_BEGIN_BODY_SIZE, "TXN_BEGIN exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_BEGIN_ACK_BODY_SIZE, "TXN_BEGIN_ACK exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_TEMPLATE_BODY_SIZE, "TXN_TEMPLATE exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_STEPS_BODY_SIZE_MAX, "TXN_STEPS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_PROGRESS_BODY_SIZE, "TXN_PROGRESS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_STATUS_BODY_SIZE, "TXN_STATUS exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_ABORT_BODY_SIZE, "TXN_ABORT exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_ROSTER_BODY_SIZE, "TXN_ROSTER exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= MESSAGE_HEADER_SIZE + TXN_ROSTER_REPORT_BODY_SIZE, "TXN_ROSTER_REPORT exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= SUBSCRIBE_WIRE_SIZE, "SUBSCRIBE exceeds control buffer");
static_assert(CONTROL_MESSAGE_MAX_WIRE_SIZE >= FRAME_WIRE_SIZE, "FRAME exceeds control buffer");

#pragma once

#include "esp_twai_onchip.h"

/*
 * A CAN controller driver the tests play the hardware of. One node exists at a
 * time. Like the real driver, it says nothing of the frame that a bus-off
 * caught in flight, and drops what was queued when the node is deleted.
 */
#define FAKE_TWAI_REFUSED_BITRATE 7

void FakeTwai_Reset(void);
const twai_onchip_node_config_t *FakeTwai_Config(void);
bool FakeTwai_IsEnabled(void);
uint32_t FakeTwai_Recoveries(void);
void FakeTwai_FinishFrame(bool success);
void FakeTwai_BusOff(void);
void FakeTwai_BecomeActive(void);
void FakeTwai_ReceiveFrame(const twai_frame_t *frame);

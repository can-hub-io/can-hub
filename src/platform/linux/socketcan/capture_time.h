#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <sys/socket.h>

/*
 * When the kernel received a message, in microseconds since epoch. A message
 * that waited in the socket keeps the time it arrived, not the time it was
 * read. ReceivedUs falls back to the current time when the kernel gave none.
 */
#define CAPTURE_TIME_CONTROL_SIZE 64

bool CaptureTime_Enable(int32_t fd);
uint64_t CaptureTime_ReceivedUs(struct msghdr *message);

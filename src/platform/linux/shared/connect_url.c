#include "platform/linux/shared/connect_url.h"

#include <stdio.h>
#include <string.h>

#define TCP_URL_PREFIX "tcp://"
#define QUIC_URL_PREFIX "quic://"
#define UNIX_URL_PREFIX "unix://"
#define TLS_URL_PREFIX "tls://"
#define LISTEN_ANY_ADDRESS "0.0.0.0"
#define PORT_DIGITS_MAX 5
#define PORT_MIN 1
#define PORT_MAX 65535
#define DECIMAL_BASE 10

static bool splitListenAddress(const char *remainder, char *bind_address, char *port_text);
static bool isPortNumber(const char *port_text);

bool ConnectUrl_ParseScheme(const char *url, uint8_t *scheme, const char **remainder)
{
    if (strncmp(url, TCP_URL_PREFIX, strlen(TCP_URL_PREFIX)) == 0) {
        *scheme = kCONNECT_SCHEME_TCP;
        *remainder = url + strlen(TCP_URL_PREFIX);
        return true;
    }
    if (strncmp(url, QUIC_URL_PREFIX, strlen(QUIC_URL_PREFIX)) == 0) {
        *scheme = kCONNECT_SCHEME_QUIC;
        *remainder = url + strlen(QUIC_URL_PREFIX);
        return true;
    }
    if (strncmp(url, UNIX_URL_PREFIX, strlen(UNIX_URL_PREFIX)) == 0) {
        *scheme = kCONNECT_SCHEME_UNIX;
        *remainder = url + strlen(UNIX_URL_PREFIX);
        return true;
    }
    if (strncmp(url, TLS_URL_PREFIX, strlen(TLS_URL_PREFIX)) == 0) {
        *scheme = kCONNECT_SCHEME_TLS;
        *remainder = url + strlen(TLS_URL_PREFIX);
        return true;
    }

    return false;
}

bool ConnectUrl_Parse(const char *url, uint8_t *scheme, char *host, char *port_text)
{
    const char *address;
    const char *separator;
    const char *close_bracket;
    size_t host_length;

    if (!ConnectUrl_ParseScheme(url, scheme, &address)) {
        return false;
    }

    if (*scheme == kCONNECT_SCHEME_UNIX) {
        if (address[0] == '\0' || strlen(address) >= CONNECT_URL_HOST_MAX) {
            return false;
        }
        snprintf(host, CONNECT_URL_HOST_MAX, "%s", address);
        port_text[0] = '\0';
        return true;
    }

    if (address[0] == '[') {
        close_bracket = strchr(address, ']');
        if (close_bracket == NULL || close_bracket[1] != ':' || close_bracket[2] == '\0') {
            return false;
        }
        host_length = (size_t)(close_bracket - address - 1);
        if (host_length == 0 || host_length >= CONNECT_URL_HOST_MAX) {
            return false;
        }
        memcpy(host, address + 1, host_length);
        host[host_length] = '\0';
        snprintf(port_text, CONNECT_URL_PORT_TEXT_MAX, "%s", close_bracket + 2);
        return true;
    }

    separator = strrchr(address, ':');
    if (separator == NULL || separator == address || separator[1] == '\0') {
        return false;
    }

    host_length = (size_t)(separator - address);
    if (host_length >= CONNECT_URL_HOST_MAX) {
        return false;
    }

    memcpy(host, address, host_length);
    host[host_length] = '\0';
    snprintf(port_text, CONNECT_URL_PORT_TEXT_MAX, "%s", separator + 1);

    return true;
}

bool ConnectUrl_SplitListenAddress(const char *remainder, char *bind_address, char *port_text)
{
    return splitListenAddress(remainder, bind_address, port_text) && isPortNumber(port_text);
}

static bool splitListenAddress(const char *remainder, char *bind_address, char *port_text)
{
    const char *separator;
    const char *close_bracket;
    size_t bind_length;

    if (remainder[0] == '[') {
        close_bracket = strchr(remainder, ']');
        if (close_bracket == NULL || close_bracket[1] != ':' || close_bracket[2] == '\0') {
            return false;
        }
        bind_length = (size_t)(close_bracket - remainder - 1);
        if (bind_length == 0 || bind_length >= CONNECT_URL_HOST_MAX) {
            return false;
        }
        memcpy(bind_address, remainder + 1, bind_length);
        bind_address[bind_length] = '\0';
        snprintf(port_text, CONNECT_URL_PORT_TEXT_MAX, "%s", close_bracket + 2);
        return true;
    }

    separator = strrchr(remainder, ':');
    if (separator == NULL) {
        if (remainder[0] == '\0') {
            return false;
        }
        snprintf(bind_address, CONNECT_URL_HOST_MAX, "%s", LISTEN_ANY_ADDRESS);
        snprintf(port_text, CONNECT_URL_PORT_TEXT_MAX, "%s", remainder);
        return true;
    }

    if (separator == remainder || separator[1] == '\0') {
        return false;
    }

    bind_length = (size_t)(separator - remainder);
    if (bind_length >= CONNECT_URL_HOST_MAX) {
        return false;
    }

    memcpy(bind_address, remainder, bind_length);
    bind_address[bind_length] = '\0';
    snprintf(port_text, CONNECT_URL_PORT_TEXT_MAX, "%s", separator + 1);

    return true;
}

static bool isPortNumber(const char *port_text)
{
    uint32_t port = 0;
    size_t i;

    if (port_text[0] == '\0' || strlen(port_text) > PORT_DIGITS_MAX) {
        return false;
    }
    for(i=0; port_text[i] != '\0'; i++) {
        if (port_text[i] < '0' || port_text[i] > '9') {
            return false;
        }
        port = port * DECIMAL_BASE + (uint32_t)(port_text[i] - '0');
    }

    return port >= PORT_MIN && port <= PORT_MAX;
}

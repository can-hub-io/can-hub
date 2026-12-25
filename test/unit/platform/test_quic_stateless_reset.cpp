#include <cest>

#include <arpa/inet.h>
#include <netinet/in.h>

#include <cstring>

extern "C" {
#include <ngtcp2/ngtcp2_crypto.h>

#include "platform/linux/quic/quic_stateless_reset.h"
}

#define SEED_SIZE 32
#define PACKET_SIZE 100
#define RESET_SIZE_MIN 21
#define SHORT_HEADER 0x40
#define LONG_HEADER 0xC0
#define SECOND_US 1000000
#define NOW_US (5 * SECOND_US)
#define PORT 7227
#define OTHER_PORT 7228

static QuicStatelessReset reset;
static uint8_t packet[PACKET_SIZE];
static uint8_t answer[PACKET_SIZE];
static uint8_t token[NGTCP2_STATELESS_RESET_TOKENLEN];
static uint8_t other_token[NGTCP2_STATELESS_RESET_TOKENLEN];

static void initReset(uint8_t seed_byte, uint16_t port);
static size_t answerTo(size_t packet_size, uint64_t now_us);
static void keepToken(uint8_t *kept);
static bool sameTokens();

describe("QuicStatelessReset", []() {
    beforeEach([]() {
        memset(packet, 0x5A, sizeof(packet));
        packet[0] = SHORT_HEADER;
        initReset(1, PORT);
    });

    it("gives the token the connection id was announced with", []() {
        ngtcp2_cid cid;
        ngtcp2_cid_init(&cid, packet + 1, QUIC_CONNECTION_CID_LENGTH);
        ngtcp2_crypto_generate_stateless_reset_token(other_token, reset.secret, sizeof(reset.secret), &cid);

        keepToken(token);

        expect(sameTokens()).toBe(true);
    });

    it("gives the same token after a restart", []() {
        keepToken(token);
        initReset(1, PORT);
        keepToken(other_token);

        expect(sameTokens()).toBe(true);
    });

    it("gives another token with another identity or on another listener", []() {
        keepToken(token);
        initReset(2, PORT);
        keepToken(other_token);
        bool same_with_other_identity = sameTokens();

        initReset(1, OTHER_PORT);
        keepToken(other_token);

        expect(same_with_other_identity).toBe(false);
        expect(sameTokens()).toBe(false);
    });

    it("is always smaller than the packet it answers", []() {
        size_t packet_size;

        for(packet_size=RESET_SIZE_MIN + 1; packet_size<=PACKET_SIZE; packet_size++) {
            size_t answer_size = answerTo(packet_size, NOW_US);

            expect(answer_size >= RESET_SIZE_MIN).toBe(true);
            expect(answer_size < packet_size).toBe(true);
        }
    });

    it("leaves packets too short to answer and long headers alone", []() {
        size_t to_empty = answerTo(0, NOW_US);
        size_t to_short = answerTo(RESET_SIZE_MIN, NOW_US);

        packet[0] = LONG_HEADER;

        expect(to_empty).toBe((size_t)0);
        expect(to_short).toBe((size_t)0);
        expect(answerTo(PACKET_SIZE, NOW_US)).toBe((size_t)0);
    });

    it("stops at its limit until the next second", []() {
        uint16_t i;

        for(i=0; i<QUIC_STATELESS_RESET_PER_SECOND_MAX; i++) {
            answerTo(PACKET_SIZE, NOW_US);
        }

        expect(answerTo(PACKET_SIZE, NOW_US + SECOND_US - 1)).toBe((size_t)0);
        expect(answerTo(PACKET_SIZE, NOW_US + SECOND_US) > 0).toBe(true);
    });
});

static void initReset(uint8_t seed_byte, uint16_t port)
{
    struct sockaddr_storage address = {};
    struct sockaddr_in *ipv4 = (struct sockaddr_in *)&address;
    uint8_t seed[SEED_SIZE];

    memset(seed, seed_byte, sizeof(seed));
    ipv4->sin_family = AF_INET;
    ipv4->sin_port = htons(port);
    QuicStatelessReset_Init(&reset, seed, sizeof(seed), &address, sizeof(*ipv4));
}

static size_t answerTo(size_t packet_size, uint64_t now_us)
{
    return QuicStatelessReset_Answer(&reset, packet, packet_size, now_us, answer, sizeof(answer));
}

static void keepToken(uint8_t *kept)
{
    size_t size = answerTo(PACKET_SIZE, NOW_US);

    memcpy(kept, answer + size - NGTCP2_STATELESS_RESET_TOKENLEN, NGTCP2_STATELESS_RESET_TOKENLEN);
}

static bool sameTokens()
{
    return memcmp(token, other_token, sizeof(token)) == 0;
}

#include <cest>

#include <cstring>

extern "C" {
#include "hub/domain/peer_directory.h"
}

#define LIVE_PEER_ID 300
#define OTHER_PEER_ID 301

static PeerDirectory directory;

describe("peer_directory", []() {
    beforeEach([]() {
        PeerDirectory_Reset(&directory);
    });

    it("allocates a peer under its id", []() {
        HubPeer *peer;

        peer = PeerDirectory_Allocate(&directory, LIVE_PEER_ID);

        expect(peer != NULL).toBe(true);
        expect(PeerDirectory_Find(&directory, LIVE_PEER_ID) == peer).toBe(true);
    });

    it("refuses a peer id that is already live", []() {
        HubPeer *first;
        HubPeer *second;

        first = PeerDirectory_Allocate(&directory, LIVE_PEER_ID);
        second = PeerDirectory_Allocate(&directory, LIVE_PEER_ID);

        expect(second == NULL).toBe(true);
        expect(PeerDirectory_Count(&directory)).toBe(1);
        expect(PeerDirectory_Find(&directory, LIVE_PEER_ID) == first).toBe(true);
    });

    it("allocates a released peer id again", []() {
        HubPeer *peer;

        PeerDirectory_Allocate(&directory, LIVE_PEER_ID);
        PeerDirectory_Release(&directory, LIVE_PEER_ID);

        peer = PeerDirectory_Allocate(&directory, LIVE_PEER_ID);

        expect(peer != NULL).toBe(true);
        expect(PeerDirectory_Count(&directory)).toBe(1);
    });

    it("allocates distinct peer ids side by side", []() {
        PeerDirectory_Allocate(&directory, LIVE_PEER_ID);
        PeerDirectory_Allocate(&directory, OTHER_PEER_ID);

        expect(PeerDirectory_Count(&directory)).toBe(2);
    });
});

#include "../src/trigger_feedback.c"
#include <assert.h>
#include <stdio.h>

static uint8_t output[24];
static int reads, writes, read_error, write_error, asleep;
static trigger_packet_t last;
static int32_t expected_id = 459533;

int rest_quiet(void) { return asleep; }
void log_line(const char *fmt, ...) { (void)fmt; }

int read_effects(int32_t id, uint8_t block[24])
{
    assert(id == expected_id);
    ++reads;
    memcpy(block, output, 24);
    return read_error;
}

int send_state(int32_t id, const trigger_packet_t *p)
{
    assert(id == expected_id);
    assert(!p->mode && !p->flags[0] && !p->flags[1] && !p->reserved);
    last = *p;
    ++writes;
    return write_error;
}

static void reset(void)
{
    trigger_feedback_close();
    expected_id = 459533;
    memset(output, 0, sizeof(output));
    reads = writes = read_error = write_error = asleep = 0;
    last = (trigger_packet_t){0};
}

static void tick(long now, int left, int right)
{
    trigger_feedback_poll(0, 459533, 1, now, left, right);
}

static void test_trigger_feedback_target_physicalPads_acceptsEveryModel(void)
{
    /* arrange */
    const pad_state_t pads[] = {
        { .conn_type = CONN_BLUETOOTH_CLASSIC, .vid = 0x054c, .pid = 0x05c4 },
        { .conn_type = CONN_BLUETOOTH_LE, .vid = 0x045e, .pid = 0x0b20 },
        { .conn_type = CONN_USB_WIRED, .vid = 0x057e, .pid = 0x2009 },
        { .conn_type = CONN_USB_DONGLE_24G, .vid = 0x2dc8, .pid = 0x3106 },
        { .conn_type = CONN_USB_WIRED }
    };
    for (size_t i = 0; i < sizeof(pads) / sizeof(pads[0]); ++i) {
        /* act */
        int32_t id = trigger_feedback_target(&pads[i], 459533);

        /* assert */
        assert(id == 459533);
        assert(!trigger_feedback_target(&pads[i], 0));
        assert(!trigger_feedback_target(&pads[i], (uint64_t)INT32_MAX + 1));
        assert(trigger_feedback_target(&pads[i], INT32_MAX) == INT32_MAX);
    }
}

static void test_trigger_feedback_target_streamAndReset_skip(void)
{
    /* arrange */
    pad_state_t input = { .conn_type = CONN_NETWORK_STREAM };

    /* act */
    int32_t stream = trigger_feedback_target(&input, 459533);
    pad_state_neutral(&input);

    /* assert */
    assert(!stream && !trigger_feedback_target(&input, 459533));
}

static void test_trigger_feedback_poll_twoPads_isolatesEffectsAndErrors(void)
{
    /* arrange */
    reset();
    output[0] = 1; output[1] = 0x21; output[3] = 2;

    /* act */
    tick(0, 255, 0);
    trigger_packet_t first = last;
    expected_id = 459534;
    output[0] = 2; output[12] = 0x26; output[13] = 4;
    trigger_feedback_poll(1, expected_id, 1, 0, 255, 60);
    trigger_packet_t second = last;
    read_error = EIO;
    trigger_feedback_poll(1, expected_id, 1, 10, 255, 60);
    trigger_packet_t cleared = last;
    read_error = 0;
    output[0] = 0;
    expected_id = 459533;
    tick(12, 0, 0);

    /* assert */
    assert(first.state[0] == 2 && !first.state[1]);
    assert(!second.state[0] && second.state[1] == 7);
    assert(!cleared.state[0] && !cleared.state[1]);
    assert(last.state[0] == 1 && !last.state[1] && writes == 4);
}

static void test_trigger_feedback_poll_noEffect_leavesInputAlone(void)
{
    /* arrange */
    reset();

    /* act */
    tick(0, 0, 255);
    tick(4, 255, 0);
    tick(8, 128, 128);
    tick(12, 0, 0);

    /* assert */
    assert(reads == 2 && !writes);
}

static void test_trigger_feedback_poll_independentSides_pressHoldRelease(void)
{
    /* arrange */
    reset();
    output[0] = 3;
    output[1] = 0x21; output[2] = 0xfe; output[3] = 3;
    output[12] = 0x25; output[13] = 0x04; output[14] = 1;

    /* act */
    tick(0, 0, 0);
    trigger_packet_t idle = last;
    tick(4, 26, 52);
    trigger_packet_t pull = last;
    tick(8, 255, 255);
    trigger_packet_t full = last;
    tick(12, 255, 255);
    int on_hold = writes;
    tick(108, 255, 255);
    tick(112, 0, 0);

    /* assert */
    assert(idle.state[0] == 1 && idle.state[1] == 3);
    assert(pull.state[0] == 2 && pull.state[1] == 4);
    assert(full.state[0] == 2 && full.state[1] == 5);
    assert(on_hold == 3 && writes == 5 && reads == 3);
    assert(!memcmp(&idle, &last, sizeof(last)));
}

static void test_trigger_feedback_poll_partialAndOff_clearOnlyRequestedSide(void)
{
    /* arrange */
    reset();
    output[0] = 2; output[12] = 0x26; output[13] = 255; output[14] = 3;

    /* act */
    tick(0, 0, 0);
    trigger_packet_t released = last;
    output[0] = 1; output[1] = 0x21; output[2] = 255; output[3] = 3;
    tick(10, 255, 255);
    trigger_packet_t both = last;
    output[1] = 5;
    tick(20, 255, 255);
    trigger_packet_t right = last;
    output[0] = 2; output[12] = 5;
    tick(30, 255, 255);
    tick(500, 255, 255);

    /* assert */
    assert(released.state[1] == 6 && both.state[0] == 2 && both.state[1] == 7);
    assert(!right.state[0] && right.state[1] == 7);
    assert(!last.state[0] && !last.state[1] && writes == 4);
}

static void test_trigger_feedback_poll_errors_stopUntilReconnect(void)
{
    /* arrange */
    reset();
    output[0] = 1; output[1] = 0x21; output[2] = 2;
    read_error = EIO;

    /* act */
    tick(0, 30, 0);
    read_error = 0;
    tick(500, 30, 0);
    int failed_reads = reads;
    write_error = -1;
    trigger_feedback_poll(0, 459533, 2, 510, 30, 0);
    trigger_feedback_poll(0, 459533, 2, 810, 30, 0);
    int failed_writes = writes;
    write_error = 0;
    trigger_feedback_poll(0, 459533, 3, 910, 30, 0);

    /* assert */
    assert(failed_reads == 1 && failed_writes == 1);
    assert(reads == 3 && writes == 2 && last.state[0] == 2);
}

static void test_trigger_feedback_poll_quietUnknownAndInvalid_noInsertion(void)
{
    /* arrange */
    reset();
    asleep = 1;
    output[0] = 3; output[1] = 0xff; output[2] = 1;
    output[12] = 0x25; output[13] = 7;

    /* act */
    tick(0, 255, 255);
    asleep = 0;
    tick(10, 255, 255);
    output[0] = 0x81;
    tick(20, 255, 255);
    tick(30, 255, 255);

    /* assert */
    assert(reads == 2 && !writes);
}

static void test_trigger_feedback_poll_readerLost_releasesOnce(void)
{
    /* arrange */
    reset();
    output[0] = 1; output[1] = 0x21; output[2] = 2;

    /* act */
    tick(0, 30, 0);
    read_error = EIO;
    tick(10, 30, 0);
    tick(20, 30, 0);

    /* assert */
    assert(reads == 2 && writes == 2 && !last.state[0] && !last.state[1]);
}

int main(void)
{
    test_trigger_feedback_target_physicalPads_acceptsEveryModel();
    test_trigger_feedback_target_streamAndReset_skip();
    test_trigger_feedback_poll_twoPads_isolatesEffectsAndErrors();
    test_trigger_feedback_poll_noEffect_leavesInputAlone();
    test_trigger_feedback_poll_independentSides_pressHoldRelease();
    test_trigger_feedback_poll_partialAndOff_clearOnlyRequestedSide();
    test_trigger_feedback_poll_errors_stopUntilReconnect();
    test_trigger_feedback_poll_quietUnknownAndInvalid_noInsertion();
    test_trigger_feedback_poll_readerLost_releasesOnce();
    puts("test_trigger_feedback: all checks passed");
    return 0;
}

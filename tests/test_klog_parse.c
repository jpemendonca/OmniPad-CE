/* How the id of a new virtual pad is read from the kernel log (src/klog_parse.h). Lines come from user reports. */
#include "klog_parse.h"

#include <stdio.h>

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void test_klog_added_device_id_loginManagerLine_isRead(void)
{
    /* arrange */
    const char *line = "<118>#LOGIN MGR# Receive Event : SCE_MBUS_EVENT_DEVICE_ADDED [DeviceId:0x20030c][type:1][subType:22][capabilityBattery:0]";

    /* act */
    uint64_t id = klog_added_device_id(line);

    /* assert */
    CHECK(id == 0x20030c, "the login manager's line gives the id, got 0x%llx", (unsigned long long)id);
}

static void test_klog_added_device_id_ummLine_isRead(void)
{
    /* arrange: the only line with an id in report AQDP, 18:46:28 */
    const char *line = "<118>[Umm] processMbusEvent() event=DEVICE_ADDED deviceId=0x11030d deviceType=22 userId=0x0(0)";

    /* act */
    uint64_t id = klog_added_device_id(line);

    /* assert */
    CHECK(id == 0x11030d, "the Umm line gives the id, got 0x%llx", (unsigned long long)id);
}

static void test_klog_added_device_id_otherType_isIgnored(void)
{
    /* arrange: the same lines for another kind of device */
    const char *login = "Receive Event : SCE_MBUS_EVENT_DEVICE_ADDED [DeviceId:0x20030c][type:1][subType:7][capabilityBattery:0]";
    const char *umm = "[Umm] processMbusEvent() event=DEVICE_ADDED deviceId=0x11030d deviceType=7 userId=0x0(0)";

    /* act */
    uint64_t a = klog_added_device_id(login), b = klog_added_device_id(umm);

    /* assert */
    CHECK(a == 0 && b == 0, "a device that is not the virtual pad is ignored, got 0x%llx 0x%llx",
          (unsigned long long)a, (unsigned long long)b);
}

static void test_klog_added_device_id_lineWithNoType_isIgnored(void)
{
    /* arrange: it could be any device */
    const char *line = "<118>[LoginMgr] [onDeviceBasicEvent] eventType=DeviceAdded / deviceId=0xa030d(656141) / userId=0xffffffff";

    /* act */
    uint64_t id = klog_added_device_id(line);

    /* assert */
    CHECK(id == 0, "a line with no type gives no id, got 0x%llx", (unsigned long long)id);
}

static void test_klog_added_device_id_otherEvent_isIgnored(void)
{
    /* arrange */
    const char *line = "[Umm] processMbusEvent() event=DEVICE_FUNCTION_CHANGED deviceId=0xa030d deviceType=22 userId=0x0(0)";

    /* act */
    uint64_t id = klog_added_device_id(line);

    /* assert */
    CHECK(id == 0, "only an added device counts, got 0x%llx", (unsigned long long)id);
}

int main(void)
{
    test_klog_added_device_id_loginManagerLine_isRead();
    test_klog_added_device_id_ummLine_isRead();
    test_klog_added_device_id_otherType_isIgnored();
    test_klog_added_device_id_lineWithNoType_isIgnored();
    test_klog_added_device_id_otherEvent_isIgnored();
    printf("test_klog_parse: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

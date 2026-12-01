#include "msd_defines.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TEST_MSD_CAPACITY 140U
#define TEST_GUARD_SIZE 16U
#define TEST_GUARD_VALUE 0xA5U

static msd_t valid_msd(void)
{
    static const char vin[] = "BSCHECALLTEST0001";
    msd_t msd;

    memset(&msd, 0, sizeof(msd));
    msd.version = ASN1_ECALL_MSD_VERSION_2;
    msd.msd_msg.msd_struct.message_identifier = 1;
    msd.msd_msg.msd_struct.control.test_ecall = true;
    msd.msd_msg.msd_struct.control.veh_type = MSD_VEHICLE_PASSENGER_M1;
    memcpy(&msd.msd_msg.msd_struct.veh_identification_number,
           vin,
           sizeof(msd.msd_msg.msd_struct.veh_identification_number));
    msd.msd_msg.msd_struct.veh_propulsion_storage_type
        .gasoline_tank_present = true;
    msd.msd_msg.msd_struct.timestamp = UINT32_C(1700000000);
    msd.msd_msg.msd_struct.veh_location.latitude = INT32_C(0x7fffffff);
    msd.msd_msg.msd_struct.veh_location.longitude = INT32_C(0x7fffffff);
    msd.msd_msg.msd_struct.veh_direction = UINT8_C(0xff);
    return msd;
}

static void assert_guard_unchanged(const uint8_t *storage)
{
    size_t index;

    for (index = TEST_MSD_CAPACITY;
         index < TEST_MSD_CAPACITY + TEST_GUARD_SIZE;
         index++)
    {
        assert(storage[index] == TEST_GUARD_VALUE);
    }
}

static void test_valid_base_and_optional_fields(void)
{
    uint8_t storage[TEST_MSD_CAPACITY + TEST_GUARD_SIZE];
    uint32_t size = 0;
    msd_t msd = valid_msd();
    QL_ERR_MSD_RESULT_E result;

    memset(storage, TEST_GUARD_VALUE, sizeof(storage));
    msd.msd_msg.msd_struct.recent_veh_location_n1_pres = true;
    msd.msd_msg.msd_struct.recent_veh_location_n1.latitudeDelta = -512;
    msd.msd_msg.msd_struct.recent_veh_location_n1.longitudeDelta = 511;
    msd.msd_msg.msd_struct.recent_veh_location_n2_pres = true;
    msd.msd_msg.msd_struct.recent_veh_location_n2.latitudeDelta = 511;
    msd.msd_msg.msd_struct.recent_veh_location_n2.longitudeDelta = -512;
    msd.msd_msg.msd_struct.number_of_passengers_pres = true;
    msd.msd_msg.msd_struct.number_of_passengers = 4;

    result = ql_msd_encode(storage, &size, msd);
    assert(result == QL_ERR_MSD_SUCCESS);
    assert(size > 0U);
    assert(size <= TEST_MSD_CAPACITY);
    assert_guard_unchanged(storage);
}

static void test_quectel_reference_vector_is_unchanged(void)
{
    static const uint8_t expected[] = {
        0x02, 0x22, 0x14, 0x07, 0x80, 0xe3, 0x0a, 0x51, 0x43,
        0x9e, 0x29, 0x55, 0xd4, 0x38, 0x00, 0x80, 0x04, 0x30,
        0x8a, 0x8c, 0x41, 0x59, 0xa4, 0x38, 0x77, 0xcf, 0x83,
        0x36, 0xd2, 0x3f, 0x41, 0x6c, 0x15, 0x05, 0x01, 0x80};
    uint8_t encoded[TEST_MSD_CAPACITY] = {0};
    uint32_t size = 0;
    msd_t msd;

    memset(&msd, 0, sizeof(msd));
    msd.version = ASN1_ECALL_MSD_VERSION_2;
    msd.msd_msg.msd_struct.message_identifier = 1;
    msd.msd_msg.msd_struct.control.automatic_activation = true;
    msd.msd_msg.msd_struct.control.test_ecall = true;
    msd.msd_msg.msd_struct.control.position_can_be_trusted = true;
    msd.msd_msg.msd_struct.control.veh_type = MSD_VEHICLE_PASSENGER_M1;
    memcpy(msd.msd_msg.msd_struct.veh_identification_number.isowmi, "ECA", 3);
    memcpy(msd.msd_msg.msd_struct.veh_identification_number.isovds, "LLEXAM", 6);
    memcpy(msd.msd_msg.msd_struct.veh_identification_number.isovis_modelyear,
           "P",
           1);
    memcpy(msd.msd_msg.msd_struct.veh_identification_number.isovis_seq_plant,
           "LE02013",
           7);
    msd.msd_msg.msd_struct.veh_propulsion_storage_type.liquid_propane_gas =
        true;
    msd.msd_msg.msd_struct.timestamp = UINT32_C(1367878452);
    msd.msd_msg.msd_struct.veh_location.latitude = INT32_C(118422000);
    msd.msd_msg.msd_struct.veh_location.longitude = -INT32_C(421902360);
    msd.msd_msg.msd_struct.veh_direction = 45;
    msd.msd_msg.msd_struct.recent_veh_location_n1_pres = true;
    msd.msd_msg.msd_struct.recent_veh_location_n1.latitudeDelta = 10;
    msd.msd_msg.msd_struct.recent_veh_location_n1.longitudeDelta = 10;
    msd.msd_msg.msd_struct.number_of_passengers_pres = true;
    msd.msd_msg.msd_struct.number_of_passengers = 3;

    assert(ql_msd_encode(encoded, &size, msd) == QL_ERR_MSD_SUCCESS);
    assert(size == sizeof(expected));
    assert(memcmp(encoded, expected, sizeof(expected)) == 0);
}

static void test_null_optional_buffers_are_rejected(void)
{
    uint8_t storage[TEST_MSD_CAPACITY + TEST_GUARD_SIZE];
    uint32_t size = UINT32_MAX;
    msd_t msd = valid_msd();
    QL_ERR_MSD_RESULT_E result;

    memset(storage, TEST_GUARD_VALUE, sizeof(storage));
    msd.msd_msg.optional_data_pres = true;
    msd.msd_msg.optional_data.oid_len = 1;
    msd.msd_msg.optional_data.oid = NULL;

    result = ql_msd_encode(storage, &size, msd);
    assert(result == QL_ERR_MSD_BADPARM);
    assert(size == 0U);
    assert_guard_unchanged(storage);
}

static void test_oversized_optional_data_is_rejected_before_overflow(void)
{
    uint8_t storage[TEST_MSD_CAPACITY + TEST_GUARD_SIZE];
    uint8_t oid[255];
    uint8_t data[255];
    uint32_t size = UINT32_MAX;
    msd_t msd = valid_msd();
    QL_ERR_MSD_RESULT_E result;

    memset(storage, TEST_GUARD_VALUE, sizeof(storage));
    memset(oid, UINT8_MAX, sizeof(oid));
    memset(data, 0x11, sizeof(data));
    msd.msd_msg.optional_data_pres = true;
    msd.msd_msg.optional_data.oid_len = UINT8_MAX;
    msd.msd_msg.optional_data.oid = oid;
    msd.msd_msg.optional_data.data_len = UINT8_MAX;
    msd.msd_msg.optional_data.data = data;

    result = ql_msd_encode(storage, &size, msd);
    assert(result == QL_ERR_MSD_OPTINAL_DATA_GLONASS);
    assert(size == 0U);
    assert_guard_unchanged(storage);
}

static void test_reasonable_optional_data_still_encodes(void)
{
    uint8_t storage[TEST_MSD_CAPACITY + TEST_GUARD_SIZE];
    uint8_t oid[] = {1, 130};
    uint8_t data[64];
    uint32_t size = 0;
    msd_t msd = valid_msd();
    QL_ERR_MSD_RESULT_E result;

    memset(storage, TEST_GUARD_VALUE, sizeof(storage));
    memset(data, 0x22, sizeof(data));
    msd.msd_msg.optional_data_pres = true;
    msd.msd_msg.optional_data.oid_len = (uint8_t)sizeof(oid);
    msd.msd_msg.optional_data.oid = oid;
    msd.msd_msg.optional_data.data_len = (uint8_t)sizeof(data);
    msd.msd_msg.optional_data.data = data;

    result = ql_msd_encode(storage, &size, msd);
    assert(result == QL_ERR_MSD_SUCCESS);
    assert(size <= TEST_MSD_CAPACITY);
    assert_guard_unchanged(storage);
}

static void test_invalid_vehicle_type_is_rejected(void)
{
    uint8_t storage[TEST_MSD_CAPACITY] = {0};
    uint32_t size = UINT32_MAX;
    msd_t msd = valid_msd();

    msd.msd_msg.msd_struct.control.veh_type = (MSD_VEHICLE_TYPE_E)99;
    assert(ql_msd_encode(storage, &size, msd) == QL_ERR_MSD_BADPARM);
    assert(size == 0U);
}

int main(void)
{
    test_valid_base_and_optional_fields();
    test_quectel_reference_vector_is_unchanged();
    test_null_optional_buffers_are_rejected();
    test_oversized_optional_data_is_rejected_before_overflow();
    test_reasonable_optional_data_still_encodes();
    test_invalid_vehicle_type_is_rejected();
    puts("MSD encoder tests passed");
    return 0;
}

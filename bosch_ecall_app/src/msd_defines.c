/*-----------------------------------------------------------------------------------------------*/
/**
  @file msd_defines.c
  @brief msd defines, ref EN 15722:2014

  CN:
  这个实现文件主要来自 Quectel sample，负责检查 MSD 字段并把 msd_t 编码成
  eCall API 需要的二进制 MSD。项目主程序不要手写 ASN.1 bit packing，而是调用
  ql_msd_encode()，这样更接近 SDK sample 的实现方式。

  EN:
  This implementation is mainly taken from the Quectel sample. It validates MSD
  fields and encodes msd_t into the binary MSD required by the eCall API. The
  application should not hand-roll ASN.1 bit packing; it calls ql_msd_encode()
  to stay close to the SDK sample implementation.
*/
/*-----------------------------------------------------------------------------------------------*/

/*-------------------------------------------------------------------------------------------------
  Copyright (c) 2019 Quectel Wireless Solution, Co., Ltd. All Rights Reserved.
  Quectel Wireless Solution Proprietary and Confidential.
-------------------------------------------------------------------------------------------------*/

/*-------------------------------------------------------------------------------------------------
  EDIT HISTORY
  This section contains comments describing changes made to the file.
  Notice that changes are listed in reverse chronological order.
  $Header: $
  when       who          what, where, why
  --------   ---          ----------------------------------------------------------
  20231110   leventli      Init
-------------------------------------------------------------------------------------------------*/

#include "msd_defines.h"
#include <ctype.h>
#include <limits.h>

#define MSD_MAX_SIZE_BYTES 140U
#define MSD_MAX_SIZE_BITS (MSD_MAX_SIZE_BYTES * 8U)

static const uint8_t printable_ascii_codes[33] =
    {
        0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
        0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x4A, 0x4B, 0x4C,
        0x4D, 0x4E, 0x50, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A};

/*-----------------------------------------------------------------------------------------------*/
/**
  @brief This function check vin.
  @param[in] vin vin info.
  @return true if the VIN is valid, false otherwise.
  @retval true VIN is valid.
  @retval false VIN is invalid
  */
/*-----------------------------------------------------------------------------------------------*/
bool is_vin_valid(msd_vin_t vin)
{
    char vinstr[sizeof(vin) + 1] = {'0'};
    size_t i = 0;

    memcpy(vinstr, (void *)&vin, sizeof(vin));

    for (i = 0; (i < sizeof(vin)) && (vinstr[i]) &&
                (NULL != strchr("0123456789ABCDEFGHJKLMNPRSTUVWXYZ", vinstr[i]));
         i++)
    {
    }

    if (i != sizeof(vin))
    {
        QL_API_LOGE("Invalid Vehicle Identification Number (%s), it must be a %zd-character string, "
                    "upper-case and it can't contain 'I', 'O' or 'Q' letters",
                    vinstr, sizeof(vin));
        return false;
    }
    else
    {
        return true;
    }
}

/*-----------------------------------------------------------------------------------------------*/
/**
 * @brief  * This function returns tha ASCII code of a character.The supported characters are 0-9 and A-Z.
 *
 * CN:
 * 把 VIN 中允许的字符映射成 EN 15722 编码用的 printable ASCII index。
 * 这里只支持 0-9 和去掉 I/O/Q 的大写字母集合；找不到时返回 -1。
 *
 * EN:
 * Maps an allowed VIN character to the printable ASCII index used by the EN
 * 15722 encoder. Only 0-9 and the uppercase VIN alphabet without I/O/Q are
 * supported; unsupported characters return -1.
 *
 * @param[in] character ascii
 * @return The ASCII coded
 */
/*-----------------------------------------------------------------------------------------------*/
static int8_t get_ascii_code(uint8_t character)
{
    int8_t index = 0;

    while ((index < 33) && (character != printable_ascii_codes[index]))
    {
        index++;
    }

    if (index == sizeof(printable_ascii_codes))
    {
        index = -1;
    }

    return index;
}

/*-----------------------------------------------------------------------------------------------*/
/**
 * @brief This function insert an 'up to 8-bit' element in the MSD message
 *
 * CN:
 * 按 bit offset 把 1 到 8 bit 的字段写入 MSD 输出 buffer。MSD 是按 bit 紧凑编码，
 * 很多字段不是整字节对齐，所以不能用普通 memcpy。
 *
 * EN:
 * Inserts a 1-to-8-bit field into the MSD output buffer at a bit offset. MSD is
 * compact bit-packed and many fields are not byte-aligned, so normal memcpy is
 * not sufficient.
 *
 * @param[in] msgOffset position in the MSD message
 * @param[in] elmtLen  Element length in bits
 * @param[in] elmtPtr Pointer to the element to insert
 * @param[out] msgPtr  updated MSD message with the new element
 * @return the updated offset after the element insertion
 */
/*-----------------------------------------------------------------------------------------------*/
static uint16_t PutBits(uint16_t msgOffset,
                        uint16_t elmtLen,
                        const uint8_t *elmtPtr,
                        uint8_t *msgPtr)
{

    register uint8_t elmtPos;
    register uint8_t msgPos;
    register uint8_t val;
    register int8_t shift;
    uint8_t mask;
    uint16_t i;
    uint8_t bitMask[8] = {0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01};

    /*
     * CN: msgOffset 是 bit 级偏移；这里先算出目标字节和字节内 bit 位置。
     * EN: msgOffset is bit-based; calculate the target byte and bit position
     *     inside that byte before writing.
     */
    msgPos = (msgOffset & 0x07); /* Modulus 8      */
    msgPtr += msgOffset >> 3;    /* integral div 8 */
    elmtPos = 8 - ((elmtLen & 0x07) ? elmtLen & 0x07 : (elmtLen & 0x07) + 8);

    for (i = 0; i < elmtLen; i++)
    {
        val = (*elmtPtr) & bitMask[elmtPos];
        mask = bitMask[elmtPos];
        shift = msgPos - elmtPos;
        if (shift >= 0)
        {
            val >>= shift;
            mask >>= shift;
        }
        else
        {
            val <<= (-shift);
            mask <<= (-shift);
        }
        *msgPtr &= ~mask;
        *msgPtr |= val;
        elmtPos++;
        msgPos++;
        if (elmtPos > 7) /* byte change in elmtPtr */
        {
            elmtPtr++;
            elmtPos = 0;
        }
        if (msgPos > 7) /* byte change in elmtPtr */
        {
            msgPtr++;
            msgPos = 0;
        }
    }
    return (msgOffset + elmtLen);
}

/*-----------------------------------------------------------------------------------------------*/
/**
 * @brief This function insert an 'up to 2-byte' element in the MSD message
 *
 * CN:
 * PutBits 处理 8 bit 以内字段；这个函数用于最长 16 bit 的字段，比如 timestamp
 * 或坐标片段等需要跨字节写入的值。
 *
 * EN:
 * PutBits handles fields up to 8 bits; this helper handles fields up to 16
 * bits, such as values that may cross byte boundaries.
 *
 * @param[in] msgOffset position in the MSD message
 * @param[in] elmtLen  Element length in bits
 * @param[in] elmtPtr Pointer to the element to insert
 * @param[out] msgPtr  updated MSD message with the new element
 * @return the updated offset after the element insertion
 */
/*-----------------------------------------------------------------------------------------------*/
static uint16_t PutTwoBytes(uint16_t msgOffset,
                            uint16_t elmtLen,
                            uint16_t element,
                            uint8_t *msgPtr)
{
    uint16_t msgOffsetCurrent = msgOffset;
    uint8_t n;
    uint16_t setBit[16] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80,
                           0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x8000};

    for (n = 0; n < elmtLen; n++)
    {
        if ((element & setBit[elmtLen - 1 - n]) != 0U)
        {
            msgPtr[(msgOffsetCurrent >> 3)] |= 0x01 << (7 - (msgOffsetCurrent & 0x07));
        }
        else
        {
            msgPtr[(msgOffsetCurrent >> 3)] &= ~(0x01 << (7 - (msgOffsetCurrent & 0x07)));
        }
        msgOffsetCurrent++;
    }

    return (msgOffset + elmtLen);
}

/*-----------------------------------------------------------------------------------------------*/
/**
 * @brief This function encodes the MSD message optional data from the elements of the MSD data structure，Only MSD version 1 is supported.
 *
 * CN:
 * 编码 MSD optional data，包括 OID 和 optional payload。当前 bosch_ecall_app MVP
 * 没有主动填 optional data，但保留 sample 实现，避免破坏后续扩展。
 *
 * EN:
 * Encodes MSD optional data, including OID and optional payload. The current
 * bosch_ecall_app MVP does not actively fill optional data, but the sample
 * implementation is kept for future extension.
 *
 * @param[in] offset offset of encoded MSD message
 * @param[in] msd_data_ptr  MSD data
 * @param[out] out_data_ptr  encoded MSD message
 * @return the MSD message optional data length in bits on success
 * @return LE_FAULT on failure
 */
/*-----------------------------------------------------------------------------------------------*/
static int32_t msd_encode_msd_messageOptionalData(uint16_t offset, msd_t *msd_data_ptr, uint8_t *out_data_ptr)
{
    int i;
    uint8_t length = msd_data_ptr->msd_msg.optional_data.oid_len;
    uint16_t encoded_oid_length = length;
    uint8_t oidLength;
    const uint8_t *optional_dataPtr = msd_data_ptr->msd_msg.optional_data.data;

    if ((length > 0U && msd_data_ptr->msd_msg.optional_data.oid == NULL) ||
        (msd_data_ptr->msd_msg.optional_data.data_len > 0U &&
         optional_dataPtr == NULL))
    {
        QL_API_LOGE("Optional MSD data has a non-zero length and a NULL pointer");
        return QL_ERR_MSD_BADPARM;
    }

    /* OID */
    /*
     * CN:
     * OID 采用 ITU-T X.690 的 base-128 编码。OID 值大于 127 时需要拆成多个
     * octet，并且前面的 octet 要把 bit 8 置 1 表示后面还有内容。
     *
     * EN:
     * OID uses ITU-T X.690 base-128 encoding. OID values greater than 127 are
     * split into multiple octets, with bit 8 set on preceding octets to indicate
     * continuation.
     */
    // The OID digit value encoding must conform to ITU-T X.690 chapter 8.20.2:
    // The contents octets shall be an (ordered) list of encodings of sub-identifiers
    // (see 8.20.3 and 8.20.4) concatenated together. Each sub-identifier is represented
    // as a series of (one or more) octets. Bit 8 of each octet indicates whether it is
    // the last in the series: bit 8 of the last octet is zero; bit 8 of each preceding octet
    // is one. Bits 7-1 of the octets in the series collectively encode the sub-identifier.
    // Conceptually, these groups of bits are concatenated to form an unsigned binary number
    // whose most significant bit is bit 7 of the first octet and whose least significant bit
    // is bit 1 of the last octet. The sub-identifier shall be encoded in the fewest possible
    // octets, that is, the leading octet of the sub-identifier shall not have the value 0x80.

    // Update OID length (+1) with OID value(s) greater than 127
    for (i = 0; i < length; i++)
    {
        if (msd_data_ptr->msd_msg.optional_data.oid[i] > 127)
        {
            encoded_oid_length++;
        }
    }
    if (encoded_oid_length > UINT8_MAX)
    {
        QL_API_LOGE("Encoded optional-data OID is too long: %u bytes",
                    (unsigned int)encoded_oid_length);
        return QL_ERR_MSD_OPTINAL_DATA_GLONASS;
    }
    if ((uint32_t)offset + 16U +
            ((uint32_t)encoded_oid_length * 8U) +
            ((uint32_t)msd_data_ptr->msd_msg.optional_data.data_len * 8U) >
        MSD_MAX_SIZE_BITS)
    {
        QL_API_LOGE("Optional MSD data exceeds the %u-byte MSD limit",
                    (unsigned int)MSD_MAX_SIZE_BYTES);
        return QL_ERR_MSD_OPTINAL_DATA_GLONASS;
    }
    oidLength = (uint8_t)encoded_oid_length;
    // Put updated OID length value
    offset = PutBits(offset, 8, &oidLength, out_data_ptr);

    /* Put OID value */
    for (i = 0; i < length; i++)
    {
        // OID encoded thru 7 bits: additional Bytes added for OID value(s) greater than 127
        if (msd_data_ptr->msd_msg.optional_data.oid[i] > 127)
        {
            uint8_t oidFirstByte = 0x00;
            uint8_t oidSecondByte = 0x00;
            // OID b7 -> OID first Byte b0
            oidFirstByte = (msd_data_ptr->msd_msg.optional_data.oid[i] >> 7) & 0x01;
            // OID first Byte: b7 set to 1
            oidFirstByte |= 0x80;
            // OID b6-b0 -> OID second Byte b6-b0
            oidSecondByte = msd_data_ptr->msd_msg.optional_data.oid[i] & 0x7F;
            offset = PutBits(offset, 8, (uint8_t *)&oidFirstByte, out_data_ptr);
            offset = PutBits(offset, 8, (uint8_t *)&oidSecondByte, out_data_ptr);
        }
        else
        {
            offset = PutBits(offset, 8, &msd_data_ptr->msd_msg.optional_data.oid[i], out_data_ptr);
        }
    }

    /* Put optional data to MSD message */
    length = msd_data_ptr->msd_msg.optional_data.data_len;
    offset = PutBits(offset, 8, &length, out_data_ptr);
    for (i = 0; i < length; i++)
    {
        offset = PutBits(offset, 8, &optional_dataPtr[i], out_data_ptr);
    }

    return offset;
}

/*-----------------------------------------------------------------------------------------------*/
/**
 * @brief This function encode msd struct
 *
 * CN:
 * 把 msd_t 结构按 EN 15722 顺序编码成二进制 MSD。字段顺序和 bit 长度非常重要，
 * 所以本项目沿用 Quectel sample 的编码流程，只在 main.c 中负责填数据。
 *
 * EN:
 * Encodes msd_t into binary MSD following the EN 15722 field order. Field order
 * and bit lengths are critical, so this project reuses the Quectel sample
 * encoder and only fills data in main.c.
 *
 * @param[in] msd_data_ptr MSD data
 * @param[out] out_data_ptr  encoded MSD message
 * @return the MSD message length in bytes on success
 * @return LE_FAULT on failure
 */
/*-----------------------------------------------------------------------------------------------*/
int32_t msd_encode_msd_message(msd_t *msd_data_ptr, uint8_t *out_data_ptr)
{
    uint8_t off = 0;
    uint16_t offset = 0;
    int i;
    uint16_t offsetV2 = 0;
    uint8_t *outDataV2Ptr;

    if (msd_data_ptr == NULL || out_data_ptr == NULL)
    {
        return QL_ERR_MSD_BADPARM;
    }

    /* MSD Format */
    if ((msd_data_ptr->version != 1) && (msd_data_ptr->version != 2))
    {
        QL_API_LOGE("MSD version %d not supported", msd_data_ptr->version);
        return QL_ERR_MSD_VERSION;
    }
    offset = PutBits(offset, 8, &msd_data_ptr->version, out_data_ptr);

    /* MSD structure size field for MSD V2 coding (left empty and compute at the end) */
    /*
     * CN: MSD V2 的 structure size 需要编码完主体后回填，所以这里先保存 offset。
     * EN: MSD V2 structure size is back-filled after encoding the body, so keep
     *     the offset here.
     */
    offsetV2 = offset;
    outDataV2Ptr = out_data_ptr;
    if (msd_data_ptr->version == 2)
    {
        /* Length for MSD structure */
        offset = PutBits(offset, 8, &off, out_data_ptr);
    }
    /* Extension bit */
    offset = PutBits(offset, 1, &off, out_data_ptr);

    /* Optional Data Presence */
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.optional_data_pres, out_data_ptr);

    /* ** MSD structure ** */
    /* Extension bit */
    offset = PutBits(offset, 1, &off, out_data_ptr);

    /* Optional field presence indication */
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n1_pres, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n2_pres, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.number_of_passengers_pres, out_data_ptr);
    /* Message Identifier */
    offset = PutBits(offset, 8, &msd_data_ptr->msd_msg.msd_struct.message_identifier, out_data_ptr);
    /* Control Type */
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.control.automatic_activation, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.control.test_ecall, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.control.position_can_be_trusted, out_data_ptr);
    /* veh_type : Only enumerated values are supported : no extension*/
    offset = PutBits(offset, 1, &off, out_data_ptr); /* extension bit */
    {
        uint8_t tmp;

        if (msd_data_ptr->msd_msg.msd_struct.control.veh_type <
                MSD_VEHICLE_PASSENGER_M1 ||
            msd_data_ptr->msd_msg.msd_struct.control.veh_type >
                MSD_VEHICLE_MOTORCYCLE_L7E)
        {
            QL_API_LOGE("Bad vehicle type value %d",
                        msd_data_ptr->msd_msg.msd_struct.control.veh_type);
            return QL_ERR_MSD_BADPARM;
        }
        tmp = (uint8_t)msd_data_ptr->msd_msg.msd_struct.control.veh_type;
        offset = PutBits(offset, 4, &tmp, out_data_ptr);
    }
    /* Vehicle identification Number */
    if (!is_vin_valid(msd_data_ptr->msd_msg.msd_struct.veh_identification_number))
    {
        QL_API_LOGE("Cannot encode Vehicle Identification Number!");
        return QL_ERR_MSD_VEH_IDENTIFI_NUMBER;
    }

    /* Each character is coded within 6 bits according to translation table */
    /* isowmi */
    for (i = 0; i < 3; i++)
    {
        uint8_t *ptr = (uint8_t *)msd_data_ptr->msd_msg.msd_struct.veh_identification_number.isowmi;
        int8_t tmp = get_ascii_code(ptr[i]);
        /* check if character is authorized */
        if (tmp < 0)
        {
            QL_API_LOGE("Unable to get ASCII code for isowmi");
            return QL_ERR_MSD_ISOWMI;
        }
        offset = PutBits(offset, 6, (uint8_t *)&tmp, out_data_ptr);
    }

    /* isovdsvds */
    for (i = 0; i < 6; i++)
    {
        uint8_t *ptr = (uint8_t *)msd_data_ptr->msd_msg.msd_struct.veh_identification_number.isovds;
        int8_t tmp = get_ascii_code(ptr[i]);
        /* check if character is authorized */
        if (tmp < 0)
        {
            QL_API_LOGE("Unable to get ASCII code for isovds");
            return QL_ERR_MSD_ISOVDS;
        }
        offset = PutBits(offset, 6, (uint8_t *)&tmp, out_data_ptr);
    }

    /* isovis_modelyear */
    for (i = 0; i < 1; i++)
    { // int32_t
        uint8_t *ptr =
            (uint8_t *)msd_data_ptr->msd_msg.msd_struct.veh_identification_number.isovis_modelyear;
        int8_t tmp = get_ascii_code(ptr[i]);
        /* check if character is authorized */
        if (tmp < 0)
        {
            QL_API_LOGE("Unable to get ASCII code for isovis_modelyear");
            return QL_ERR_MSD_ISOVIS_MODELYEAR;
        }
        offset = PutBits(offset, 6, (uint8_t *)&tmp, out_data_ptr);
    }

    /* isovis_seq_plant */
    for (i = 0; i < 7; i++)
    {
        uint8_t *ptr =
            (uint8_t *)msd_data_ptr->msd_msg.msd_struct.veh_identification_number.isovis_seq_plant;
        int8_t tmp = get_ascii_code(ptr[i]);
        /* check if character is authorized */
        if (tmp < 0)
        {
            QL_API_LOGE("Unable to get ASCII code for isovis_seq_plant");
            return QL_ERR_MSD_ISOVIS_SEQPLAN;
        }
        offset = PutBits(offset, 6, (uint8_t *)&tmp, out_data_ptr);
    }

    /* VehiclePropulsionStorageType */
    /* Extension bit */
    offset = PutBits(offset, 1, &off, out_data_ptr);

    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.gasoline_tank_present, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.diesel_tank_present, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.compressed_ntural_gas, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.liquid_propane_gas, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.electric_energy_storage, out_data_ptr);
    offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.hydrogen_storage, out_data_ptr);
    if (msd_data_ptr->version == 2)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.other_storage, out_data_ptr);
    }

    if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.gasoline_tank_present)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.gasoline_tank_present, out_data_ptr);
    }
    if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.diesel_tank_present)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.diesel_tank_present, out_data_ptr);
    }
    if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.compressed_ntural_gas)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.compressed_ntural_gas, out_data_ptr);
    }
    if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.liquid_propane_gas)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.liquid_propane_gas, out_data_ptr);
    }
    if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.electric_energy_storage)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.electric_energy_storage, out_data_ptr);
    }
    if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.hydrogen_storage)
    {
        offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.hydrogen_storage, out_data_ptr);
    }
    if (msd_data_ptr->version == 2)
    {
        if (msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.other_storage)
        {
            offset = PutBits(offset, 1, (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.veh_propulsion_storage_type.other_storage, out_data_ptr);
        }
    }

    /* Timestamp ( 32 bits ==> 4 * 8 bits ==> to check order ) */
    {
        uint8_t *ptr = (uint8_t *)&msd_data_ptr->msd_msg.msd_struct.timestamp;

        for (i = 0; i < 4; i++)
        {
            offset = PutBits(offset, 8, (uint8_t *)&ptr[3 - i], out_data_ptr);
        }
    }

    /* veh_location idem on 32 bits for latitude and longitude */
    /* latitude */
    {
        int32_t latitudeTmp = msd_data_ptr->msd_msg.msd_struct.veh_location.latitude;
        uint8_t *ptr = (uint8_t *)&latitudeTmp;
        if ((latitudeTmp < -324000000) || (latitudeTmp > 324000000))
        {
            if (latitudeTmp != 0x7FFFFFFF)
            {
                QL_API_LOGE("Bad latitude value.%d", latitudeTmp);
                return QL_ERR_MSD_LATITUDE;
            }
        }
        latitudeTmp += 0x80000000;
        for (i = 0; i < 4; i++)
        {
            offset = PutBits(offset, 8, (uint8_t *)&ptr[3 - i], out_data_ptr);
        }
    }

    /* longitude */
    {
        int32_t longitudeTmp = msd_data_ptr->msd_msg.msd_struct.veh_location.longitude;
        uint8_t *ptr = (uint8_t *)&longitudeTmp;
        if ((longitudeTmp < -648000000) || (longitudeTmp > 648000000))
        {
            if (longitudeTmp != 0x7FFFFFFF)
            {
                QL_API_LOGE("Bad longitude value.%d", longitudeTmp);
                return QL_ERR_MSD_LONGITUDE;
            }
        }
        longitudeTmp += 0x80000000;
        for (i = 0; i < 4; i++)
        {
            offset = PutBits(offset, 8, (uint8_t *)&ptr[3 - i], out_data_ptr);
        }
    }

    /* veh_direction */
    if (msd_data_ptr->msd_msg.msd_struct.veh_direction > 179)
    {
        if (msd_data_ptr->msd_msg.msd_struct.veh_direction != 0xFF)
        {
            QL_API_LOGE("Bad Vehicle direction.%d (> 179 degrees && != 255)", msd_data_ptr->msd_msg.msd_struct.veh_direction);
            return QL_ERR_MSD_VEH_DIRECTION;
        }
    }
    offset = PutBits(offset, 8, &msd_data_ptr->msd_msg.msd_struct.veh_direction, out_data_ptr);

    /* Optional field */
    /* recent_veh_location_n1 */
    if (msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n1_pres)
    {
        int32_t latitudeDeltaTmp, longitudeDeltaTmp;
        /* latitudeDelta */
        latitudeDeltaTmp = msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n1.latitudeDelta;
        if ((latitudeDeltaTmp < ASN1_LATITUDE_DELTA_MIN) ||
            (latitudeDeltaTmp > ASN1_LATITUDE_DELTA_MAX))
        {
            QL_API_LOGE("Bad latitude delta 1 value.%d", latitudeDeltaTmp);
            return QL_ERR_MSD_VEH_LAT_LOCATION1;
        }
        latitudeDeltaTmp += 512;
        offset = PutTwoBytes(offset,
                             10,
                             (uint16_t)latitudeDeltaTmp,
                             out_data_ptr);

        /* longitudeDelta */
        longitudeDeltaTmp = msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n1.longitudeDelta;
        if ((longitudeDeltaTmp < ASN1_LONGITUDE_DELTA_MIN) ||
            (longitudeDeltaTmp > ASN1_LONGITUDE_DELTA_MAX))
        {
            QL_API_LOGE("Bad longitude delta 1 value.%d", longitudeDeltaTmp);
            return QL_ERR_MSD_VEH_LON_LOCATION1;
        }
        longitudeDeltaTmp += 512;
        offset = PutTwoBytes(offset,
                             10,
                             (uint16_t)longitudeDeltaTmp,
                             out_data_ptr);
    }

    /* recent_veh_location_n2 */
    if (msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n2_pres)
    {
        int32_t latitudeDeltaTmp, longitudeDeltaTmp;
        /* latitudeDelta */
        latitudeDeltaTmp = msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n2.latitudeDelta;
        if ((latitudeDeltaTmp < ASN1_LATITUDE_DELTA_MIN) ||
            (latitudeDeltaTmp > ASN1_LATITUDE_DELTA_MAX))
        {
            QL_API_LOGE("Bad latitude delta 2 value.%d", latitudeDeltaTmp);
            return QL_ERR_MSD_VEH_LAT_LOCATION2;
        }

        latitudeDeltaTmp += 512;
        offset = PutTwoBytes(offset,
                             10,
                             (uint16_t)latitudeDeltaTmp,
                             out_data_ptr);

        /* longitudeDelta */
        longitudeDeltaTmp = msd_data_ptr->msd_msg.msd_struct.recent_veh_location_n2.longitudeDelta;
        if ((longitudeDeltaTmp < ASN1_LONGITUDE_DELTA_MIN) ||
            (longitudeDeltaTmp > ASN1_LONGITUDE_DELTA_MAX))
        {
            QL_API_LOGE("Bad longitude delta 2 value.%d", longitudeDeltaTmp);
            return QL_ERR_MSD_VEH_LON_LOCATION2;
        }
        longitudeDeltaTmp += 512;
        offset = PutTwoBytes(offset,
                             10,
                             (uint16_t)longitudeDeltaTmp,
                             out_data_ptr);
    }

    /* number_of_passengers */
    if (msd_data_ptr->msd_msg.msd_struct.number_of_passengers_pres)
    {
        offset = PutBits(offset, 8, &msd_data_ptr->msd_msg.msd_struct.number_of_passengers, out_data_ptr);
    }

    /* optional_data */
    if (msd_data_ptr->msd_msg.optional_data_pres)
    {
        int32_t optional_offset = msd_encode_msd_messageOptionalData(
            offset,
            msd_data_ptr,
            out_data_ptr);
        if (optional_offset < 0)
        {
            return optional_offset;
        }
        offset = (uint16_t)optional_offset;
    }

    /* Check the offset value, if > 1120 (MSD_MAX_SIZE (140) * 8 */
    if ((uint32_t)offset > MSD_MAX_SIZE_BITS)
    {
        QL_API_LOGE("Bad offset value %d bits", offset);
        return QL_ERR_MSD_GENERIC;
    }
    else
    {
        uint16_t msd_msgLen = 0;
        /* Convert MSD message length in bits to length in Bytes */
        if (offset % 8)
        {
            /* Modulo 8 bits requires a one Byte extension */
            msd_msgLen = (offset / 8) + 1;
        }
        else
        {
            msd_msgLen = (offset / 8);
        }

        QL_API_LOGD("MSD length %d Bytes for %d Bits", msd_msgLen, offset);

        if (msd_data_ptr->version == 2)
        {
            /* MSD structure size for MSD V2 coding */
            uint8_t msdV2StructLen = (uint8_t)(msd_msgLen - 2U);
            QL_API_LOGD("MSD version 2: offset %d, MSD struct length %d", offsetV2, msdV2StructLen);
            (void)PutBits(offsetV2, 8, &msdV2StructLen, outDataV2Ptr);
        }

        return msd_msgLen;
    }
}

/*-----------------------------------------------------------------------------------------------*/
/**
  @brief This function encode msd struct

  CN:
  对外的 MSD 编码入口。bosch_ecall_app/src/main.c 调用这个函数，把已经填好的
  msd_t 转成 ql_voice_ecall_dial() 需要的 MSD byte array。

  EN:
  Public MSD encoder entry point. bosch_ecall_app/src/main.c calls this function
  to convert a filled msd_t into the MSD byte array required by
  ql_voice_ecall_dial().

  @param[out] p_built_msd built MSD
  @param[out] p_built_msd_size Size of the built MSDvoid
  @param[in] msd_content msd struct
  @return QL_ERR_MSD_SUCCESS encode success
  @retval QL_ERR_MSD_BADPARM error param
  @retval QL_ERR_MSD_VEH_IDENTIFI_NUMBER
  */
/*-----------------------------------------------------------------------------------------------*/
QL_ERR_MSD_RESULT_E ql_msd_encode(uint8_t *p_built_msd, uint32_t *p_built_msd_size, msd_t msd_content)
{
    int iRet = QL_ERR_MSD_SUCCESS;

    if (NULL == p_built_msd || NULL == p_built_msd_size)
    {
        return QL_ERR_MSD_BADPARM;
    }
    *p_built_msd_size = 0;

    /*
     * CN: 编码失败时直接返回具体 MSD 错误码，主程序会把错误写入日志并停止拨号。
     * EN: On encoding failure, return the specific MSD error code; the main app
     *     logs it and stops before dialing.
     */
    // Encode MSD message
    iRet = msd_encode_msd_message(&msd_content, p_built_msd);
    if (iRet < 0)
    {
        QL_API_LOGE("Unable to encode the MSD! Please verify your settings in the config tree.");
        return iRet;
    }
    else
    {
        *p_built_msd_size = (uint32_t)iRet;
    }

    return QL_ERR_MSD_SUCCESS;
}
/*-----------------------------------------------------------------------------------------------*/
/**
  @brief This function print hex buff.

  CN:
  调试用 hex dump。dry run 时可以直接把输出截图放进报告，或和 PSAP simulator
  收到的 MSD 进行人工对比。

  EN:
  Debug hex dump. During dry run, the output can be captured in the report or
  compared manually with the MSD received by a PSAP simulator.

  @param[in] msd msd info.
  @param[in] msd_len msd length.
  */
/*-----------------------------------------------------------------------------------------------*/
void print_msd_hexstr(uint8_t *msd, uint32_t msd_len)
{
    unsigned int i, j;

    for (i = 0; i < msd_len + ((msd_len % 16) ? (16 - msd_len % 16) : 0); i++)
    {
        /* print offset */
        if (i % 16 == 0)
        {
            printf("0x%04x: ", (unsigned int)i);
        }

        /* print hex data */
        if (i < msd_len)
        {
            printf("%02x ", (unsigned int)(0xFF & msd[i]));
        }
        else /* end of block, just aligning for ASCII dump */
        {
            printf("   ");
        }
        /* print ASCII dump */
        if (i % 16 == (16 - 1))
        {
            for (j = i - (16 - 1); j <= i; j++)
            {
                if (j >= msd_len) /* end of block, not really printing */
                {
                    putchar(' ');
                }
                else if (isprint((msd[j] & 0x7F))) /* printable char */
                {
                    putchar(0xFF & msd[j]);
                }
                else /* other char */
                {
                    putchar('.');
                }
            }
            putchar('\n');
        }
    }
}

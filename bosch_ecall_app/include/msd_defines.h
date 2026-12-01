/*-----------------------------------------------------------------------------------------------*/
/**
  @file msd_defines.h
  @brief msd defines, ref EN 15722:2014

  CN:
  这个文件主要来自 Quectel sample，用来定义 EN 15722 MSD 的数据结构、
  枚举和 ql_msd_encode() 接口。bosch_ecall_app/src/main.c 负责填充业务字段，
  本文件负责描述编码器需要的结构形状。

  EN:
  This file is mainly taken from the Quectel sample. It defines EN 15722 MSD
  data structures, enums, and the ql_msd_encode() interface. bosch_ecall_app/
  src/main.c fills the application fields; this file describes the structure
  shape expected by the encoder.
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

#ifndef _MSD_DEFINES_
#define _MSD_DEFINES_

#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>

#if defined(__GNUC__)
#define QL_MSD_PRINTF_FORMAT(format_index, first_argument) \
    __attribute__((format(printf, format_index, first_argument)))
#else
#define QL_MSD_PRINTF_FORMAT(format_index, first_argument)
#endif

static inline void ql_msd_log(const char *level,
                              const char *function,
                              int line,
                              const char *format,
                              ...) QL_MSD_PRINTF_FORMAT(4, 5);

static inline void ql_msd_log(const char *level,
                              const char *function,
                              int line,
                              const char *format,
                              ...)
{
    va_list args;

    fprintf(stdout,
            "[%s][%s_%d][%lld] ",
            level,
            function,
            line,
            (long long)time(NULL));
    va_start(args, format);
    vfprintf(stdout, format, args);
    va_end(args);
    fputc('\n', stdout);
}

#define QL_API_LOGD(...) ql_msd_log("DBG", __func__, __LINE__, __VA_ARGS__)
#define QL_API_LOGE(...) ql_msd_log("ERR", __func__, __LINE__, __VA_ARGS__)

#define ASN1_LATITUDE_DELTA_MAX 511
#define ASN1_LATITUDE_DELTA_MIN -512
#define ASN1_LONGITUDE_DELTA_MAX 511
#define ASN1_LONGITUDE_DELTA_MIN -512
#define ASN1_ECALL_MSD_VERSION_1 1
#define ASN1_ECALL_MSD_VERSION_2 2

#define QL_ECALL_MAX_VIN 20

typedef enum
{
    QL_ERR_MSD_NONE = 0,
    QL_ERR_MSD_SUCCESS = QL_ERR_MSD_NONE,
    QL_ERR_MSD_GENERIC = -(QL_ERR_MSD_NONE + 1),               /**<  MSD Generic ERROR. */
    QL_ERR_MSD_BADPARM = -(QL_ERR_MSD_NONE + 2),               /**<  MSD Bad parameter ERROR. */
    QL_ERR_MSD_VERSION = -(QL_ERR_MSD_NONE + 3),               /**<  MSD VERSION ERROR. */
    QL_ERR_MSD_ISOWMI = -(QL_ERR_MSD_NONE + 2),                /**<  MSD wmi ERROR. */
    QL_ERR_MSD_ISOVDS = -(QL_ERR_MSD_NONE + 4),                /**<  MSD vds ERROR. */
    QL_ERR_MSD_ISOVIS_MODELYEAR = -(QL_ERR_MSD_NONE + 5),      /**<  MSD model year ERROR. */
    QL_ERR_MSD_ISOVIS_SEQPLAN = -(QL_ERR_MSD_NONE + 6),        /**<  MSD seplan ERROR. */
    QL_ERR_MSD_LATITUDE = -(QL_ERR_MSD_NONE + 7),              /**<  MSD latitude ERROR. */
    QL_ERR_MSD_LONGITUDE = -(QL_ERR_MSD_NONE + 8),             /**<  MSD longitude ERROR. */
    QL_ERR_MSD_VEH_DIRECTION = -(QL_ERR_MSD_NONE + 9),         /**<  MSD veh_direction ERROR. */
    QL_ERR_MSD_VEH_LAT_LOCATION1 = -(QL_ERR_MSD_NONE + 10),    /**<  MSD recent_veh_location_n1 latitude ERROR. */
    QL_ERR_MSD_VEH_LON_LOCATION1 = -(QL_ERR_MSD_NONE + 11),    /**<  MSD recent_veh_location_n1 longitude ERROR. */
    QL_ERR_MSD_VEH_LAT_LOCATION2 = -(QL_ERR_MSD_NONE + 12),    /**<  MSD recent_veh_location_n2 latitude ERROR. */
    QL_ERR_MSD_VEH_LON_LOCATION2 = -(QL_ERR_MSD_NONE + 13),    /**<  MSD recent_veh_location_n2 longitude ERROR. */
    QL_ERR_MSD_VEH_IDENTIFI_NUMBER = -(QL_ERR_MSD_NONE + 14),  /**<  MSD vehIdentification Number ERROR. */
    QL_ERR_MSD_OPTINAL_DATA_GLONASS = -(QL_ERR_MSD_NONE + 15), /**<  MSD Optional Data For Era Glonass  ERROR. */
} QL_ERR_MSD_RESULT_E;

typedef enum
{
    MSD_VEHICLE_PASSENGER_M1 = 0, ///< Passenger vehicle (Class M1)
    MSD_VEHICLE_BUS_M2,           ///< Buses and coaches (Class M2)
    MSD_VEHICLE_BUS_M3,           ///< Buses and coaches (Class M3)
    MSD_VEHICLE_COMMERCIAL_N1,    ///< Light commercial vehicles (Class N1)
    MSD_VEHICLE_HEAVY_N2,         ///< Heavy duty vehicles (Class N2)
    MSD_VEHICLE_HEAVY_N3,         ///< Heavy duty vehicles (Class N3)
    MSD_VEHICLE_MOTORCYCLE_L1E,   ///< Motorcycles (Class L1e)
    MSD_VEHICLE_MOTORCYCLE_L2E,   ///< Motorcycles (Class L2e)
    MSD_VEHICLE_MOTORCYCLE_L3E,   ///< Motorcycles (Class L3e)
    MSD_VEHICLE_MOTORCYCLE_L4E,   ///< Motorcycles (Class L4e)
    MSD_VEHICLE_MOTORCYCLE_L5E,   ///< Motorcycles (Class L5e)
    MSD_VEHICLE_MOTORCYCLE_L6E,   ///< Motorcycles (Class L6e)
    MSD_VEHICLE_MOTORCYCLE_L7E,   ///< Motorcycles (Class L7e)
} MSD_VEHICLE_TYPE_E;

typedef enum
{
    ECALL_MSD_PROPULSION_TYPE_GASOLINE = 0x1,
    ECALL_MSD_PROPULSION_TYPE_DIESEL = 0x2,
    ECALL_MSD_PROPULSION_TYPE_NATURALGAS = 0x4,
    ECALL_MSD_PROPULSION_TYPE_PROPANE = 0x8,
    ECALL_MSD_PROPULSION_TYPE_ELECTRIC = 0x10,
    ECALL_MSD_PROPULSION_TYPE_HYDROGEN = 0x20,
    ECALL_MSD_PROPULSION_TYPE_OTHER = 0x40,
} ECALL_MSD_PROPULSION_TYPE_E;

typedef enum
{
    MSD_COORDINATE_SYSTEM_TYPE_ABSENT, //< Coordinate system type is absent
    MSD_COORDINATE_SYSTEM_TYPE_WGS84,  //< Coordinate system type WGS-84
    MSD_COORDINATE_SYSTEM_TYPE_PZ90    //< Coordinate system type PZ-90
} ECALL_MSD_COORINATE_SYSTEM_TYPE_E;

typedef struct __attribute__((__packed__))
{
    char isowmi[3];           // World Manufacturer Index (WMI)
    char isovds[6];           // Vehicle Type Descriptor (VDS)
    char isovis_modelyear[1]; // Modelyear from Vehicle Identifier Section (VIS)
    char isovis_seq_plant[7]; // Plant code + sequential number from Vehicle Identifier Section (VIS)
} msd_vin_t;

typedef struct
{
    bool automatic_activation;
    bool test_ecall;
    bool position_can_be_trusted;
    MSD_VEHICLE_TYPE_E veh_type;
} msd_control_t;

typedef struct
{
    bool gasoline_tank_present;
    bool diesel_tank_present;
    bool compressed_ntural_gas;
    bool liquid_propane_gas;
    bool electric_energy_storage;
    bool hydrogen_storage;
    bool other_storage;
} msd_vehicle_propulsion_storage_type_t;

typedef struct
{
    int32_t latitude;
    int32_t longitude;
} msd_vehicle_location_t;

/**< msd opvehicle location.*/
typedef struct
{
    int32_t latitudeDelta;
    int32_t longitudeDelta;
} msd_vehicle_location_delta_t;

/**< msd optional.*/
typedef struct
{
    uint8_t oid_len;
    uint8_t data_len;
    uint8_t *oid;
    uint8_t *data;
} msd_optional_data_t;

/**<  msd data. see EN15722*/
typedef struct
{
    uint8_t message_identifier;
    msd_control_t control;
    msd_vin_t veh_identification_number;
    msd_vehicle_propulsion_storage_type_t veh_propulsion_storage_type;
    uint32_t timestamp;
    msd_vehicle_location_t veh_location;
    uint8_t veh_direction;
    /* Optional */
    bool recent_veh_location_n1_pres;
    msd_vehicle_location_delta_t recent_veh_location_n1;
    /* Optional */
    bool recent_veh_location_n2_pres;
    msd_vehicle_location_delta_t recent_veh_location_n2;
    /* Optional */
    bool number_of_passengers_pres;
    uint8_t number_of_passengers;
} msd_structure_t;

/**< Data structure describing the MSD with the additional optional data.*/
typedef struct
{
    msd_structure_t msd_struct;
    /* Optional */
    bool optional_data_pres;
    msd_optional_data_t optional_data;
} msd_message_t;

/** Data structure describing the MSD message.*/
typedef struct
{
    uint8_t version;
    msd_message_t msd_msg;
} msd_t;

/*-----------------------------------------------------------------------------------------------*/
/**
  @brief This function encode msd struct
  @param[out] p_built_msd built MSD
  @param[out] p_built_msd_size Size of the built MSDvoid
  @param[in] msd_content msd struct
  @return QL_ERR_MSD_SUCCESS encode success
  @retval QL_ERR_MSD_BADPARM error param
  @retval QL_ERR_MSD_VEH_IDENTIFI_NUMBER
  */
/*-----------------------------------------------------------------------------------------------*/
QL_ERR_MSD_RESULT_E ql_msd_encode(uint8_t *p_built_msd, uint32_t *p_built_msd_size, msd_t msd_content);

/*-----------------------------------------------------------------------------------------------*/
/**
  @brief This function check vin.
  @param[in] vin vin info.
  @return true if the VIN is valid, false otherwise.
  @retval true VIN is valid.
  @retval false VIN is invalid
  */
/*-----------------------------------------------------------------------------------------------*/
bool is_vin_valid(msd_vin_t vin);

/*-----------------------------------------------------------------------------------------------*/
/**
  @brief This function print hex buff.
  @param[in] msd msd info.
  @param[in] msd_len msd length.
  */
/*-----------------------------------------------------------------------------------------------*/
void print_msd_hexstr(uint8_t *msd, uint32_t msd_len);

#endif // _MSD_DEFINES_

#include <stdint.h>

#define MAX_CELLS            8u      /* 배터리 팩 최대 셀 수 */
#define CELL_VOLT_MIN_MV     3000    /* 셀 저전압 임계값 (mV) */
#define CELL_VOLT_MAX_MV     4200    /* 셀 과전압 임계값 (mV) */
#define CELL_TEMP_MAX_DC     600     /* 셀 과열 임계값 (0.1 deg C 단위) */
#define CELL_TEMP_MIN_DC     (-200)  /* 셀 저온 임계값 (0.1 deg C 단위) */
#define VOLT_IMBALANCE_MV    150     /* 셀 간 전압 불균형 임계값 (mV) */

/* 배터리 상태 코드 */
typedef enum {
    BMS_OK = 0,
    BMS_WARN_IMBALANCE,
    BMS_FAULT_OVERVOLT,
    BMS_FAULT_UNDERVOLT,
    BMS_FAULT_OVERTEMP,
    BMS_FAULT_UNDERTEMP
} BmsStatus;

/* 충/방전 제어 명령 */
typedef enum {
    CMD_IDLE = 0,
    CMD_CHARGE,
    CMD_DISCHARGE,
    CMD_SHUTDOWN
} BmsCommand;

/* 개별 셀 정보 */
typedef struct {
    uint16_t voltage_mv;    /* 셀 전압 (mV) */
    int16_t  temp_dc;       /* 셀 온도 (0.1 deg C) */
    uint8_t  is_balancing;  /* 밸런싱 동작 여부 */
} BatteryCell;

/* 배터리 팩 전체 정보 */
typedef struct {
    BatteryCell cells[MAX_CELLS];
    uint8_t     cell_count;
    uint16_t    pack_voltage_mv;
    int16_t     max_temp_dc;
    BmsStatus   status;
} BatteryPack;



uint8_t g_voltage_divisor;


uint16_t bms_scaled_average__(const BatteryPack *pack)
{
    uint8_t i;
    uint32_t sum_mv = 0u;

    for (i = 0u; i < pack->cell_count; i++) {
        sum_mv += pack->cells[i].voltage_mv;
    }

    return (uint16_t)(sum_mv / g_voltage_divisor);
}


int bms_init(BatteryPack *pack, uint8_t cell_count)
{
    uint8_t i;

    if (pack == 0) {
        return -1;
    }
    if (cell_count == 0u || cell_count > MAX_CELLS) {
        return -1;
    }

    pack->cell_count = cell_count;
    pack->pack_voltage_mv = 0u;
    pack->max_temp_dc = CELL_TEMP_MIN_DC;
    pack->status = BMS_OK;

    for (i = 0u; i < cell_count; i++) {
        pack->cells[i].voltage_mv = 0u;
        pack->cells[i].temp_dc = 0;
        pack->cells[i].is_balancing = 0u;
    }

    return 0;
}


int bms_update_cell(BatteryPack *pack, uint8_t index,
                    uint16_t voltage_mv)
{
    pack->cells[index].voltage_mv = voltage_mv;
//    pack->cells[index].temp_dc = temp_dc;

    return 0;
}


uint16_t bms_average_voltage(const BatteryPack *pack)
{
    uint8_t i;
    uint32_t sum_mv = 0u;

    if (pack == 0 || pack->cell_count == 0u) {
        return 0u;
    }

    for (i = 0u; i < pack->cell_count; i++) {
        sum_mv += pack->cells[i].voltage_mv;
    }

    return (uint16_t)(sum_mv / pack->cell_count);
}


static void bms_aggregate(BatteryPack *pack)
{
    uint8_t i;
    uint16_t sum_mv = 0u;
    int16_t max_t = CELL_TEMP_MIN_DC;

    for (i = 0u; i < pack->cell_count; i++) {
        sum_mv = (uint16_t)(sum_mv + pack->cells[i].voltage_mv);
        if (pack->cells[i].temp_dc > max_t) {
            max_t = pack->cells[i].temp_dc;
        }
    }

    pack->pack_voltage_mv = sum_mv;
    pack->max_temp_dc = max_t;
}


static uint8_t bms_check_imbalance(const BatteryPack *pack)
{
    uint8_t i;
    uint16_t min_v = 0xFFFFu;
    uint16_t max_v = 0u;

    for (i = 0u; i < pack->cell_count; i++) {
        uint16_t v = pack->cells[i].voltage_mv;
        if (v < min_v) {
            min_v = v;
        }
        if (v > max_v) {
            max_v = v;
        }
    }

    if ((uint16_t)(max_v - min_v) > VOLT_IMBALANCE_MV) {
        return 1u;
    }
    return 0u;
}


BmsStatus bms_diagnose(BatteryPack *pack)
{
    uint8_t i;

    if (pack == 0) {
        return BMS_FAULT_UNDERVOLT;
    }

    bms_aggregate(pack);

    for (i = 0u; i < pack->cell_count; i++) {
        uint16_t v = pack->cells[i].voltage_mv;
        int16_t t = pack->cells[i].temp_dc;

        if (v > CELL_VOLT_MAX_MV) {
            pack->status = BMS_FAULT_OVERVOLT;
            return pack->status;
        }
        if (v < CELL_VOLT_MIN_MV) {
            pack->status = BMS_FAULT_UNDERVOLT;
            return pack->status;
        }
        if (t > CELL_TEMP_MAX_DC) {
            pack->status = BMS_FAULT_OVERTEMP;
            return pack->status;
        }
        if (t < CELL_TEMP_MIN_DC) {
            pack->status = BMS_FAULT_UNDERTEMP;
            return pack->status;
        }
    }

    if (bms_check_imbalance(pack) != 0u) {
        pack->status = BMS_WARN_IMBALANCE;
        return pack->status;
    }

    pack->status = BMS_OK;
    return pack->status;
}

/*
 * 진단 결과에 따라 충/방전 제어 명령을 결정한다.
 */
BmsCommand bms_control(BatteryPack *pack)
{
    BmsStatus st;

    if (pack == 0) {
        return CMD_SHUTDOWN;
    }

    st = bms_diagnose(pack);

    switch (st) {
        case BMS_OK:
            /* 평균 셀 전압이 충분히 낮으면 충전, 아니면 방전 가능 */
            if (pack->pack_voltage_mv <
                (uint16_t)(pack->cell_count * (uint16_t)4000)) {
                return CMD_CHARGE;
            }
            return CMD_DISCHARGE;

        case BMS_WARN_IMBALANCE:
            /* 불균형 시 밸런싱을 위해 충/방전 중단 */
            return CMD_IDLE;

        case BMS_FAULT_OVERVOLT:
        case BMS_FAULT_UNDERVOLT:
        case BMS_FAULT_OVERTEMP:
        case BMS_FAULT_UNDERTEMP:
        default:
            return CMD_SHUTDOWN;
    }
}

#include "board_identity.h"

#include "main.h"
#include <stdio.h>

void board_uid_text(char text[25])
{
    (void)snprintf(text, 25U, "%08lX%08lX%08lX", (unsigned long)HAL_GetUIDw0(),
                   (unsigned long)HAL_GetUIDw1(), (unsigned long)HAL_GetUIDw2());
}

const uint8_t *board_mac_address(void)
{
    static uint8_t mac[6];
    if (mac[0] == 0) {
        const uint32_t uid[3] = { HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2() };
        board_mac_from_uid(uid, mac);
    }
    return mac;
}

board_phy_model_t board_phy_model(void)
{
    return BOARD_PHY_YT8512H;
}

uint8_t board_slot_code(void)
{
    /* 三脚同属GPIOB，一次取样，避免三次读取拼出跨时刻电平。 */
    const uint32_t levels = B1_SLOT_ID0_PORT->IDR;
    return (uint8_t)(((levels & B1_SLOT_ID0_PIN) != 0U ? 1U : 0U) |
                     ((levels & B1_SLOT_ID1_PIN) != 0U ? 2U : 0U) |
                     ((levels & B1_SLOT_ID2_PIN) != 0U ? 4U : 0U));
}

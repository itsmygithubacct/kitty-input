#include "kitty_input.h"

#include <string.h>

/*
 * Linux js indices are the rank of an event code among the codes a device
 * advertises. drivers/input/joydev.c joydev_connect (Linux 6.12) walks
 * absbit from 0 upward for axes. Buttons walk keybit from BTN_JOYSTICK
 * (0x120) through KEY_MAX, then from BTN_MISC (0x100) up to BTN_JOYSTICK.
 * EV_FF and codes below BTN_MISC (KEY_RECORD on the Series pad) are not
 * js controls. A second evdev node (touchpad, IMU) is a different js device
 * and is not part of these maps.
 *
 * Named controls are positions. On xpad, BTN_X is defined as BTN_NORTH
 * (input-event-codes.h) but xpad360_process_packet reports the physical
 * west button (Xbox X, data[3] bit 6) on BTN_X and the physical north
 * button (Xbox Y, data[3] bit 7) on BTN_Y. hid-playstation and
 * hid-nintendo report the Linux gamepad positions instead.
 *
 * Indices below were counted from each driver's input_set_capability /
 * input_set_abs_params set, not from the order of input_report_* calls.
 */

/* xpad_common_btn + xpad360_btn + xpad_abs + xpad_abs_triggers + xpad_abs_pad,
 * mapping flags 0, xtype Xbox 360 / 360 wireless / One. drivers/input/joystick/xpad.c
 * xpad_init_input. Sorted codes:
 *   buttons 0x130 0x131 0x133 0x134 0x136 0x137 0x13a 0x13b 0x13c 0x13d 0x13e
 *   axes    0x00 0x01 0x02 0x03 0x04 0x05 0x10 0x11
 * BTN_TRIGGER_HAPPY (Elite paddles, 360 wireless d-pad buttons) sorts after
 * 0x13e, and the 360 wireless special case still advertises ABS_HAT0, so
 * those mapping flags do not move the named indices. MAP_TRIGGERS_TO_BUTTONS
 * does, and those names fall through to this fallback.
 */
static const kittyin_pad_layout layout_xpad = {
    "xpad",
    {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10
    },
    {
        0, 1, 2, 3, 4, 5, 6, 7
    }
};

/* XTYPE_XBOX branch of xpad_init_input: xpad_btn (BTN_C, BTN_Z) instead of
 * xpad360_btn, mapping 0. Sorted buttons:
 *   0x130 0x131 0x132 0x133 0x134 0x135 0x13a 0x13b 0x13d 0x13e
 * Axes match layout_xpad. No LB, RB or guide.
 */
static const kittyin_pad_layout layout_xpad_classic = {
    "xpad-classic",
    {
        0, 1, 3, 4, KITTYIN_PAD_ABSENT, KITTYIN_PAD_ABSENT,
        6, 7, KITTYIN_PAD_ABSENT, 8, 9
    },
    {
        0, 1, 2, 3, 4, 5, 6, 7
    }
};

/* hid-playstation.c ps_gamepad_buttons + ps_gamepad_create. DualSense and
 * DualShock 4 both use ps_gamepad_create. Linux 6.12 hid-sony no longer
 * claims DS4 (sony_register_touchpad); the v1 product string is kept so a
 * name from that era still selects this set. Sorted buttons:
 *   0x130 0x131 0x133 0x134 0x136 0x137 0x138 0x139 0x13a 0x13b 0x13c 0x13d 0x13e
 * BTN_TL2/BTN_TR2 are the digital triggers and are not named buttons.
 * Axes match xpad: ABS_X Y Z RX RY RZ HAT0X HAT0Y. Reports use
 * BTN_SOUTH=cross, BTN_EAST=circle, BTN_NORTH=triangle, BTN_WEST=square.
 */
static const kittyin_pad_layout layout_playstation = {
    "playstation",
    {
        0, 1, 3, 2, 4, 5, 8, 9, 10, 11, 12
    },
    {
        0, 1, 2, 3, 4, 5, 6, 7
    }
};

/* hid-nintendo.c procon_button_mappings + joycon_config_left_stick /
 * right_stick / dpad for joycon_type_is_procon. BTN_Z (capture) sorts
 * between BTN_WEST and BTN_TL. ZL/ZR are BTN_TL2/BTN_TR2, not axes.
 * Sorted buttons:
 *   0x130 0x131 0x133 0x134 0x135 0x136 0x137 0x138 0x139
 *   0x13a 0x13b 0x13c 0x13d 0x13e
 * Axes: ABS_X Y RX RY HAT0X HAT0Y (no ABS_Z / ABS_RZ).
 * Positions: BTN_SOUTH=B, BTN_EAST=A, BTN_NORTH=X, BTN_WEST=Y.
 */
static const kittyin_pad_layout layout_switch_pro = {
    "switch-pro",
    {
        0, 1, 3, 2, 5, 6, 9, 10, 11, 12, 13
    },
    {
        0, 1, KITTYIN_PAD_ABSENT, 2, 3, KITTYIN_PAD_ABSENT, 4, 5
    }
};

/* Longest prefix of the JSIOCGNAME string wins. xpad copies xpad_device[].name
 * onto the input device (xpad_init_input). hid-playstation and hid-nintendo
 * copy the HID product string (ps_allocate_input_dev with a null suffix;
 * joycon_input_create sets input->name = hdev->name).
 */
static const struct {
    const char *prefix;
    const kittyin_pad_layout *layout;
} name_table[] = {
    /* xpad_device, mapping 0, XTYPE_XBOX360 or XTYPE_XBOXONE. */
    {"Microsoft X-Box 360 pad", &layout_xpad},
    {"Microsoft X-Box One", &layout_xpad},
    {"Microsoft Xbox Series", &layout_xpad},
    {"Generic X-Box pad", &layout_xpad},
    /* MAP_DPAD_TO_BUTTONS plus the 360-wireless hat special case. */
    {"Xbox 360 Wireless Receiver", &layout_xpad},
    /* xpad_device XTYPE_XBOX, mapping 0. "X-Box pad" is not a prefix of
     * "X-Box 360 pad" or "X-Box One". */
    {"Microsoft X-Box pad", &layout_xpad_classic},
    {"Microsoft Xbox Controller S", &layout_xpad_classic},
    /* xpad_device vendor 0x2dc8, mapping 0. Longer than the Switch prefix. */
    {"8BitDo Pro 2 Wired Controller fox Xbox", &layout_xpad},
    {"8BitDo Pro 2 Wired Controller", &layout_xpad},
    {"8BitDo Ultimate 2C Wireless Controller", &layout_xpad},
    /* Switch mode is not its own hid-nintendo id. A pad that speaks the
     * Pro Controller protocol is claimed as USB_DEVICE_ID_NINTENDO_PROCON
     * and advertises procon_button_mappings. xpad replaces the three
     * XInput names above; any other 8BitDo product string uses that set.
     */
    {"8BitDo", &layout_switch_pro},
    {"8Bitdo", &layout_switch_pro},
    /* HID product strings copied through ps_allocate_input_dev. */
    {"Sony Interactive Entertainment DualSense", &layout_playstation},
    {"Sony Interactive Entertainment Wireless Controller", &layout_playstation},
    {"Sony Computer Entertainment Wireless Controller", &layout_playstation},
    /* Official product string, and the longer name some stacks advertise. */
    {"Nintendo Switch Pro Controller", &layout_switch_pro},
    {"Pro Controller", &layout_switch_pro}
};

const kittyin_pad_layout *kittyin_pad_layout_for_name(const char *device_name)
{
    const kittyin_pad_layout *found = &layout_xpad;
    size_t best = 0u;
    size_t index;

    if (device_name == NULL || device_name[0] == '\0')
        return &layout_xpad;
    for (index = 0u; index < sizeof name_table / sizeof name_table[0];
         ++index) {
        size_t length = strlen(name_table[index].prefix);

        if (length > best &&
            strncmp(device_name, name_table[index].prefix, length) == 0) {
            best = length;
            found = name_table[index].layout;
        }
    }
    return found;
}

static const kittyin_pad_layout *layout_or_xpad(const kittyin_pad_layout *layout)
{
    return layout != NULL ? layout : &layout_xpad;
}

int kittyin_pad_button_index(const kittyin_pad_layout *layout,
                             kittyin_pad_button button)
{
    if ((int)button < 0 || button >= KITTYIN_PAD_BUTTON_COUNT)
        return KITTYIN_PAD_ABSENT;
    return (int)layout_or_xpad(layout)->button[button];
}

int kittyin_pad_axis_index(const kittyin_pad_layout *layout,
                           kittyin_pad_axis axis)
{
    if ((int)axis < 0 || axis >= KITTYIN_PAD_AXIS_COUNT)
        return KITTYIN_PAD_ABSENT;
    return (int)layout_or_xpad(layout)->axis[axis];
}

int kittyin_pad_button_from_raw(const kittyin_pad_layout *layout, int raw)
{
    kittyin_pad_button button;

    layout = layout_or_xpad(layout);
    for (button = KITTYIN_PAD_SOUTH; button < KITTYIN_PAD_BUTTON_COUNT;
         ++button) {
        if ((int)layout->button[button] == raw)
            return (int)button;
    }
    return KITTYIN_PAD_ABSENT;
}

int kittyin_pad_axis_from_raw(const kittyin_pad_layout *layout, int raw)
{
    kittyin_pad_axis axis;

    layout = layout_or_xpad(layout);
    for (axis = KITTYIN_PAD_LX; axis < KITTYIN_PAD_AXIS_COUNT; ++axis) {
        if ((int)layout->axis[axis] == raw)
            return (int)axis;
    }
    return KITTYIN_PAD_ABSENT;
}

int kittyin_pad_canonical_button(const kittyin_pad_layout *layout, int raw)
{
    int named = kittyin_pad_button_from_raw(layout, raw);

    if (named < 0)
        return KITTYIN_PAD_ABSENT;
    return kittyin_pad_button_index(&layout_xpad, (kittyin_pad_button)named);
}

int kittyin_pad_canonical_axis(const kittyin_pad_layout *layout, int raw)
{
    int named = kittyin_pad_axis_from_raw(layout, raw);

    if (named < 0)
        return KITTYIN_PAD_ABSENT;
    return kittyin_pad_axis_index(&layout_xpad, (kittyin_pad_axis)named);
}

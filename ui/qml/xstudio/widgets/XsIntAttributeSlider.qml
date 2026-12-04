// SPDX-License-Identifier: Apache-2.0
import QtQuick

import QtQuick.Layouts


import xStudio 1.0

XsFloatAttributeSlider {
    min_: integer_min ? integer_min : 0.0
    max_: integer_max ? integer_max : 1.0
    step_: 1
    property var displayText: value_.toFixed(0)

}
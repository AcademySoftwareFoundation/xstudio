// SPDX-License-Identifier: Apache-2.0
import QtQuick

Rectangle {
    id: line
    color: "white"
    clip: false
    Rectangle {
        x: 1
        y: 1
        width: parent.width
        height: parent.height
        color: "black"
        antialiasing: line.antialiasing
    }
}

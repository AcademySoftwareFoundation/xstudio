// SPDX-License-Identifier: Apache-2.0
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick
import QuickFuture
import QuickPromise

// These imports are necessary to have access to custom QML types that are
// part of the xSTUDIO UI implementation.
import xStudio 1.0
import xstudio.qml.models 1.0
import "."

// Our Overlay is based on a transparent rectangle that simply fills the
// xSTUDIO view. Within this we draw the overlay graphics as required.
Item {

    // Note that viewport overlays are instanced by the Viewport QML instance
    // which has the id 'viewport' and is visible to us here. To learn more
    // about the viewport see files Xsview.qml and qml_view.cpp from
    // the xSTUDIO source code.

    // The size of the handle is a user preference. Sizes are even numbers so that
    // everything stays on the pixel grid when the wipe is not rotated.
    property real crosshair_size: 2*Math.round(Math.max(60, Math.min(600, wipe_handle_size ? wipe_handle_size : 160))/2)
    property real circle_size: 2*Math.round(Math.max(12, Math.min(28, crosshair_size/11))/2)
    property real rotate_handle_size: 2*Math.round(Math.max(8, Math.min(24, crosshair_size/13))/2)
    opacity: 0.7

    id: control
    width: crosshair_size
    height: crosshair_size
    x: wipe_area.x+wipe_position.x*wipe_area.width-crosshair_size/2
    y: wipe_area.y+wipe_position.y*wipe_area.height-crosshair_size/2

    // wipe_position is normalised to this rectangle. It is the whole viewport, or the
    // image if the wipe is locked to the image.
    property var image_boundaries: view.imageBoundariesInViewport ? view.imageBoundariesInViewport : []
    property bool locked_to_image: lock_to_image == true && image_boundaries.length > 0
    property rect wipe_area: locked_to_image ? image_boundaries[0] : Qt.rect(0, 0, parent.width, parent.height)

    property bool hovered: ma.containsMouse || ma.pressed

    visible: title == viewportPlayhead.compare_mode && viewportPlayhead.numSubPlayheads > 1

    // everything in here rotates with the wipe line
    Item {

        id: gizmo
        anchors.fill: parent
        rotation: wipe_angle ? wipe_angle : 0
        property bool off_axis: rotation % 90 != 0

        WipeShadowLine {
            antialiasing: gizmo.off_axis
            height: crosshair_size/2-circle_size/2
            width: 1
            x: crosshair_size/2
        }

        WipeShadowLine {
            antialiasing: gizmo.off_axis
            height: crosshair_size/2-circle_size/2
            width: 1
            y: crosshair_size-height
            x: crosshair_size/2
        }

        WipeShadowLine {
            antialiasing: gizmo.off_axis
            width: crosshair_size/4-circle_size/2
            height: 1
            y: crosshair_size/2
            x: crosshair_size/2-circle_size/2-width
        }

        WipeShadowLine {
            antialiasing: gizmo.off_axis
            width: crosshair_size/4-circle_size/2
            height: 1
            x: crosshair_size/2+circle_size/2
            y: crosshair_size/2
        }

        Rectangle {
            height: circle_size
            width: circle_size
            radius: circle_size/2
            x: parent.width/2+1-radius
            y: parent.width/2+1-radius
            color: "transparent"
            border.color: "black"
            MouseArea {
                id: ma
                anchors.fill: parent
                hoverEnabled: true
                onPressed: (mouse)=> {
                    x0=mouse.x-width/2
                    y0=mouse.y-height/2
                }
                onDoubleClicked: wipe_angle = 0
                property real x0
                property real y0
                onPositionChanged: (mouse)=> {
                    if (pressed) {
                        // wipe_position can't go outside the viewport or we'd lose
                        // it offscreen and wouldn't be able to get it back
                        var pt = mapToItem(view, mouse.x-x0, mouse.y-y0);
                        if (locked_to_image) {
                            // stay on the image and inside the viewport
                            pt.x = Math.max(0, Math.min(view.width, pt.x))
                            pt.y = Math.max(0, Math.min(view.height, pt.y))
                            pt.x = Math.max(0, Math.min(1, (pt.x-wipe_area.x)/wipe_area.width))
                            pt.y = Math.max(0, Math.min(1, (pt.y-wipe_area.y)/wipe_area.height))
                        } else {
                            pt.x = Math.max(0.01, Math.min(0.99, pt.x/view.width))
                            pt.y = Math.max(0.01, Math.min(0.99, pt.y/view.height))
                        }
                        var a = wipe_position
                        a.x = pt.x
                        a.y = pt.y
                        wipe_position = a
                    }
                }
            }

        }

        Rectangle {
            id: target
            height: circle_size
            width: circle_size
            radius: circle_size/2
            x: parent.width/2-radius
            y: parent.width/2-radius
            color: hovered ? XsStyleSheet.accentColor : "transparent"
            border.color: "white"
        }

        // Handles to rotate the wipe line. There is one at each end, so that one can
        // always be reached when the wipe is close to the edge of the viewport.
        Repeater {

            model: [-1, 1]

            Rectangle {

                id: rotate_handle
                required property int modelData
                height: rotate_handle_size
                width: rotate_handle_size
                radius: rotate_handle_size/2
                x: gizmo.width/2-radius
                y: gizmo.height/2-radius+modelData*crosshair_size/2
                color: rotate_ma.containsMouse || rotate_ma.pressed ? XsStyleSheet.accentColor : "black"
                border.color: "white"

                MouseArea {
                    id: rotate_ma
                    anchors.fill: parent
                    anchors.margins: -4
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onPositionChanged: (mouse)=> {
                        if (pressed) {
                            // vector from the centre of the wipe to the pointer. This
                            // must be measured in the item that does not rotate.
                            var pt = mapToItem(control, mouse.x, mouse.y)
                            var dx = (pt.x-control.width/2)*rotate_handle.modelData
                            var dy = (pt.y-control.height/2)*rotate_handle.modelData
                            if (dx == 0 && dy == 0) return
                            var angle = Math.atan2(-dx, dy)*180/Math.PI
                            // hold shift to snap to 15 degree steps
                            if (mouse.modifiers & Qt.ShiftModifier) {
                                angle = Math.round(angle/15)*15
                            }
                            wipe_angle = angle
                        }
                    }
                    onDoubleClicked: wipe_angle = 0
                }
            }
        }
    }

    // This accesses the attribute group called wipe_layout_attrs. It contains
    // the wipe position and angle, see the cpp code for where this comes from
    XsModuleData {
        id: wipe_attrs
        modelDataName: "wipe_layout_attrs"
    }

    // Here we make an alias to attach to the Wipe attr that we need
    XsAttributeValue {
        id: __wipe_position
        attributeTitle: "Wipe Position"
        model: wipe_attrs
    }
    property alias wipe_position: __wipe_position.value

    XsAttributeValue {
        id: __wipe_angle
        attributeTitle: "Wipe Angle"
        model: wipe_attrs
    }
    property alias wipe_angle: __wipe_angle.value

    XsAttributeValue {
        id: __wipe_handle_size
        attributeTitle: "Wipe Handle Size"
        model: wipe_attrs
    }
    property alias wipe_handle_size: __wipe_handle_size.value

    XsAttributeValue {
        id: __lock_to_image
        attributeTitle: "Lock Wipe To Image"
        model: wipe_attrs
    }
    property alias lock_to_image: __lock_to_image.value

}

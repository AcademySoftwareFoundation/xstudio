import QtQuick
import QtQuick.Layouts
import Qt.labs.qmlmodels
//

import xStudio 1.0
import xstudio.qml.models 1.0
import xstudio.qml.helpers 1.0
import xstudio.qml.viewport 1.0
import "."

Item{

    width: parent.width;
    height: (XsStyleSheet.primaryButtonStdHeight+(XsStyleSheet.panelPadding*2))*opacity
    visible: opacity != 0.0

    Behavior on opacity {NumberAnimation{ duration: 150 }}

    property string actionbar_model_data_name

    property var showContextMenu: null

    // this gives us access to the 'role' data of the entry in the session model
    // for the current on-screen media SOURCE
    property var fileName: {
        let rt = ""
        if (typeof(viewportPlayhead.playheadImageURI) == "string") {
            rt = helpers.fileFromURL(viewportPlayhead.playheadImageURI)
        }
        if (typeof(viewportPlayhead.playheadAudioURI) == "string") {
            if (viewportPlayhead.playheadAudioURI == "no audio") {
                rt += " / no audio"
            } else {
                let aud = helpers.fileFromURL(viewportPlayhead.playheadAudioURI)
                if (aud != "" && aud != rt)
                    rt += " / " + aud
            }
        }
        return rt
    }

    RowLayout{
        x: XsStyleSheet.panelPadding
        spacing: 1
        width: parent.width-(x*2)
        height: XsStyleSheet.primaryButtonStdHeight
        anchors.verticalCenter: parent.verticalCenter

        XsModuleData {
            id: dockables

            modelDataName: "dockable viewport toolboxes"
        }

        Repeater {
            model: dockables
            XsPrimaryButton {

                Layout.preferredWidth: 40
                Layout.preferredHeight: parent.height
                text: title ? title : ""
                imgSrc: icon_path ? icon_path : ""
                isActive: visible_doc_widgets.indexOf(title) != -1
                //enabled: button_enabled
                onClicked: {
                    var isHidden = isActive
                    toggle_dockable_widget(title, left_right_dock_widget_qml_code != undefined)
                    // set the 'activated' role data. This will send a message
                    // to the backend Module that the dockable widget has been
                    // either hidden or shown
                    activated = isHidden ? 0 : 1
                }
                onVisibleChanged: {
                    // if the button is hidden, this means the viewport has
                    // been hidden (e.g. by user changing a tab or layout)
                    // so we force the annotation tool off
                    if (!visible) {
                        activated = 0;
                    }
                }

                // in the backend, if a hotkey was provided when the dockable
                // widget was declared, the hotkey press is signalled to us
                // by setting the user_data role data on the attribute - it
                // is a json including a 'context' key which tells us the name
                // of the viewport that the hotkey was pressed in. Here we
                // cross check with the name of the viewport
                property var userData: user_data
                onUserDataChanged: {
                    if (typeof userData == "object" && typeof userData.context == "string") {
                        if (userData.context == view.name) {
                            var isHidden = isActive
                            toggle_dockable_widget(title, left_right_dock_widget_qml_code != undefined)
                            activated = isHidden ? 0 : 1
                        }
                    }
                }

                // Here if the 'qml_code' role data is provided this means the plugin wants us to 
                // create a custom widget for the shelf with the provided qml code. This custom
                // widget must position itself in the parent button
                property var dynamic_widget: null
                property var qml_code_: qml_code
                onQml_code_Changed: {
                    if (qml_code != undefined && qml_code != "") {
                        dynamic_widget = Qt.createQmlObject(qml_code, this)
                    }
                }

            }
        }

        // additional shelf buttons to launch pop-out floating windows for
        // e.g. grading tools, notes panel
        Repeater {
            model: orderedPopoutWindowsModel

            delegate: chooser

            DelegateChooser {
                id: chooser
                role: "qml_widget"

                DelegateChoice {
                    roleValue: ""

                    XsPrimaryButton {
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: parent.height

                        imgSrc: icon_path
                        text: view_name
                        isActive: window_is_visible
                        onClicked: window_is_visible = !window_is_visible
                    }
                }
                DelegateChoice {
                    Item {
                        Layout.preferredWidth: dynamic_widget ? dynamic_widget.preferredWidth : 40
                        Layout.preferredHeight: parent.height

                        property var dynamic_widget: null
                        property var qml_code_: qml_widget
                        onQml_code_Changed: {
                            dynamic_widget = Qt.createQmlObject(qml_widget, this)
                        }
                    }
                }
            }
        }

        XsText {
            Layout.fillWidth: true
            Layout.preferredHeight: parent.height

            text: fileName
            font.bold: true
            elide: Text.ElideMiddle

            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                propagateComposedEvents: true

                onClicked:{
                    parent.elide = parent.elide == Text.ElideRight? Text.ElideMiddle : Text.ElideRight
                }

                XsToolTip{
                    text: parent.parent.text
                    visible: parent.containsMouse && parent.parent.truncated
                    width: parent.parent.textWidth //== 0? 0 : 150
                }
            }
        }

        XsPrimaryButton{
            Layout.preferredWidth: 40
            Layout.preferredHeight: parent.height

            visible: !isPopoutViewer
            imgSrc: "qrc:/icons/tv_displays.svg"
            text: "Pop-Out Viewer"
            isActive: appWindow.popoutIsOpen
            onClicked: appWindow.toggle_popout_viewer()
            toolTip: "Open Pop-Out Viewer"
            hotkeyNameForTooltip: "Open Pop-Out Viewer"

        }

        XsPrimaryButton {
            Layout.preferredWidth: 40
            Layout.preferredHeight: parent.height

            imgSrc: "qrc:/icons/reset_tv.svg"
            text: "Reset Display"
            onClicked: view.reset()

            toolTip: "Reset Display"
            hotkeyNameForTooltip: "Reset Viewport"
        }

        XsModuleData {
            id: actionbar_model_data

            modelDataName: actionbar_model_data_name
        }

        Repeater {
            model: actionbar_model_data

            delegate: XsPrimaryButton{
                Layout.preferredWidth: 40
                Layout.preferredHeight: parent.height

                imgSrc: title == "Zoom" ? "qrc:/icons/zoom_in.svg" : "qrc:/icons/pan.svg"
                text: title
                isActive: value
                onClicked: value = !value
            }
        }

        XsPrimaryButton{
            Layout.preferredWidth: 40
            Layout.preferredHeight: parent.height

            imgSrc: "qrc:/icons/more_vert.svg"
            onClicked: showContextMenu(x, y)
        }
    }
}
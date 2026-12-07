// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Layouts
import Qt.labs.qmlmodels

import xstudio.qml.models 1.0
import xStudio 1.0

XsWindow {

	id: dialog
	width: 450
	height: r1.count*20 + 120


    property var attributesGroupName: ""
    property var descriptionGroupName: ""

    XsModuleData {
        id: description_set
        modelDataName: descriptionGroupName
    }
    XsAttributeValue {
        id: __description
        attributeTitle: "description"
        model: description_set
    }
    property alias description: __description.value

    XsModuleData {
        id: attribute_set
        modelDataName: attributesGroupName
    }

    property bool self_destroy: false

    onVisibleChanged: {
        if (!visible) {
            destroy()
        }
    }

    XsLabel {
        anchors.centerIn: parent
        text: "No settings/attributes to modify."
        visible: r1.count == 0
    }

    RowLayout {

        anchors.fill: parent
        anchors.margins: 10

        ColumnLayout {

            Layout.margins: 5

            Repeater {

                // N.B the 'combo_box_options' attribute is propagated via the
                // XsToolBox which instantiates the BasicViewportMaskButton
                model: attribute_set
                id: r1

                Rectangle {

                    height: 20
                    color: "transparent"
                    width: label_metrics.width
                    Layout.alignment: Qt.AlignRight

                    XsText {
                        id: thetext
                        anchors.fill: parent
                        text: title ? title : ""
                        horizontalAlignment: Text.AlignRight
                        verticalAlignment: Text.AlignVCenter
                        y: index*20
                    }

                    TextMetrics {
                        id:     label_metrics
                        font:   thetext.font
                        text:   thetext.text
                    }
                }

            }
        }

        ColumnLayout {

            Layout.fillWidth: true
            Layout.margins: 5

            Repeater {

                model: attribute_set
                y: 5
                delegate: chooser

                DelegateChooser {
                    id: chooser
                    role: "type"

                    DelegateChoice {
                        roleValue: "FloatScrubber";
                        XsFloatAttributeSlider {
                            height: 20
                            Layout.fillWidth: true
                        }
                    }

                    DelegateChoice {
                        roleValue: "IntegerValue";
                        XsIntAttributeSlider {
                            height: 20
                            Layout.fillWidth: true
                        }
                    }

                    DelegateChoice {
                        roleValue: "ColourAttribute";
                        XsColourChooser {
                            height: 20
                            Layout.fillWidth: true
                        }
                    }


                    DelegateChoice {
                        roleValue: "OnOffToggle";
                        Rectangle {
                            color: "transparent"
                            height: 20
                            Layout.fillWidth: true
                            XsBoolAttributeCheckBox {
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.topMargin: 2
                                anchors.bottomMargin: 2
                            }
                        }
                    }

                    DelegateChoice {
                        roleValue: "LineEdit";
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 20
                            XsStringAttributeControl {
                                anchors.fill: parent
                            }
                        }
                    }

                    DelegateChoice {
                        roleValue: "ComboBox";
                        Rectangle {
                            height: 20
                            Layout.fillWidth: true
                            color: "transparent"
                            XsComboBox {
                                model: combo_box_options
                                anchors.fill: parent
                                property var value_: value ? value : null
                                onValue_Changed: {
                                    currentIndex = indexOfValue(value_)
                                }
                                Component.onCompleted: currentIndex = indexOfValue(value_)
                                onCurrentValueChanged: {
                                    if (value != currentValue) {
                                        value = currentValue;
                                    }
                                }
                            }
                        }
                    }

                }

            }
        }
    }

    XsIcon {

        anchors.right: closeButton.left
        anchors.bottom: parent.bottom
        anchors.margins: 10
        width: height
        height: closeButton.height
        source: "qrc:/icons/help.svg"
        imgOverlayColor: ma.containsMouse ? XsStyleSheet.accentColor : XsStyleSheet.hintColor
        antialiasing: true
        smooth: true
        visible: description != undefined

        MouseArea {
            id: ma
            anchors.fill: parent
            hoverEnabled: true
        }

        XsToolTip {
            text: description
            visible: ma.containsMouse
            x: 0 //#TODO: flex/pointer
            y_reposition: -1.0
            maxWidth: dialog.width*0.8
        }

    }


    XsSimpleButton {
        id: closeButton
        text: qsTr("Close")
        width: XsStyleSheet.primaryButtonStdWidth*2
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 10
        onClicked: {
            dialog.close()
        }
    }

}
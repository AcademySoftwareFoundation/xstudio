// SPDX-License-Identifier: Apache-2.0
import QtQuick


import QtQuick.Layouts



import xStudio 1.0
import xstudio.qml.models 1.0
import xstudio.qml.helpers 1.0

import "../data_indicators"
import "../../delegates"
import "../../functions"

Rectangle {

    id: listItem
    width: parent.width
    implicitHeight: itemRowHeight + drag_target_indicator.height
    color: "transparent"

    property color hintColor: XsStyleSheet.hintColor

    property bool isSelected: false
    property bool isDragTarget: false


    // these are referenced by XsMediaThumbnailImage and XsMediaListMouseArea
    property real mouseX
    property real mouseY
    property bool hovered: false



    property bool playOnClick: false
    property bool isOnScreen: actorUuidRole == currentPlayhead.mediaUuid

    property var actorUuidRole__: actorUuidRole
    onActorUuidRole__Changed: setSelectionIndex( modelIndex() )

    Connections {
        target: mediaSelectionModel
        function onSelectedIndexesChanged() {
            setSelectionIndex( modelIndex() )
        }
    }

    Connections {
        target: mediaListModelData
        function onSearchStringChanged() {
            setSelectionIndex( modelIndex() )
        }
    }


    XsMediaItemFunctions {
        id: functions
    }

    property var setSelectionIndex: functions.setSelectionIndex
    property var toggleSelection: functions.toggleSelection
    property var exclusiveSelect: functions.exclusiveSelect
    property var inclusiveSelect: functions.inclusiveSelect

    property int selectionIndex: 0

    function modelIndex() {
        return helpers.makePersistent(mediaListModelData.rowToSourceIndex(index))
    }

    property color highlightColor: XsStyleSheet.accentColor
    property color bgColorPressed: Qt.darker(XsStyleSheet.accentColor, 3)
    property color bgColorNormal: "transparent"

    //background:
    Rectangle {
        id: itemBg
        anchors.fill: parent
        color: isSelected ? bgColorPressed : bgColorNormal
    }

    Rectangle {
        id: drag_target_indicator
        width: parent.width
        height: visible ? 4 : 0
        visible: isDragTarget
        color: XsStyleSheet.accentColor
        Behavior on height { NumberAnimation{duration: 250} }
        y: dragToEnd ? parent.height-height : 0
    }

    property var mediaSourceMetadataFields: mediaDisplayInfoRole

    property bool fieldsReady: typeof mediaSourceMetadataFields == "object"

    property bool isActive: isOnScreen
    property real panelPadding: XsStyleSheet.panelPadding
    property real itemPadding: XsStyleSheet.panelPadding/2

    property real headerThumbWidth: 1
    property color headerThumbColor: XsStyleSheet.widgetBgNormalColor


    // Note: DelegateChooser has a flaw .. if the 'role' value that drives
    // the choice changes AFTER completion, it does not trigger a switch of
    // the DelegateChoice so I've rolled my own
    Component {

        id: chooser
        Item {
            property var what: data_type
            width: loader.width
            height: loader.height
            onWhatChanged: {
                if (what == "flag") {
                    loader.sourceComponent = flag_indicator
                } else if (what == "thumbnail") {
                    loader.sourceComponent = thumbnail
                } else if (what == "media_name") {
                    loader.sourceComponent = media_name
                } else if (what == "index") {
                    loader.sourceComponent = selection_index
                } else if (what == "notes") {
                    loader.sourceComponent = notes_indicator
                } else {
                    loader.sourceComponent = metadata_value
                }
            }
            Loader {
                id: loader
            }
            Component {
                id: flag_indicator
                XsMediaFlagIndicator{
                    width: size
                    height: itemRowHeight
                }
            }
            Component {
                id: metadata_value
                XsMediaTextItem {
                    text: fieldsReady ? index < mediaSourceMetadataFields.length ? mediaSourceMetadataFields[index] : "" : ""
                    width: size
                    height: itemRowHeight
                }
            }
            Component {
                id: media_name
                XsMediaTextItem {
                    text: nameRole
                    width: size
                    height: itemRowHeight
                }
            }
            Component {
                id: selection_index
                XsMediaTextItem {
                    text: selectionIndex && !notify.visible ? selectionIndex : ""
                    width: size
                    height: itemRowHeight
                    leftMargin: 2
                    isIndex: true
                    // notify widget
                    property bool forcedHover: hovered

                    XsNotification {
                        id: notify
                        hovered: forcedHover
                        anchors.centerIn: parent

                        width: Math.min(parent.width, parent.height) - 5
                        height: Math.min(parent.width, parent.height) - 5
                        visible: notificationRole !== undefined && notificationRole.length
                        text: notificationRole !== undefined && notificationRole.length ? notificationRole[0].text : ""
                        type: notificationRole !== undefined && notificationRole.length ? notificationRole[0].type : ""
                        percentage: notificationRole !== undefined && notificationRole.length ? notificationRole[0].progress_percent || 0.0 : 0.0
                    }
                }
            }
            Component {
                id: notes_indicator
                XsMediaNotesIndicator{
                    width: size
                    height: itemRowHeight
                }
            }
            Component {
                id: thumbnail
                XsMediaThumbnailImage {
                    width: size
                    height: itemRowHeight
                    showBorder: isOnScreen
                }
            }
        }
    }

    DelegateModel {

        id: media_columns_model
        model: columns_root_model
        delegate: chooser

    }

    Item {

        width: parent.width
        height: itemRowHeight
        y: dragToEnd ? 0 : drag_target_indicator.height

        Rectangle{
            id: rowDividerLine
            width: parent.width;
            height: headerThumbWidth
            color: XsStyleSheet.widgetBgNormalColor
            anchors.bottom: parent.bottom
            z: 100 // on-top of thumbnails etc.
        }

        ListView {
            anchors.fill: parent
            model: media_columns_model
            orientation: ListView.Horizontal
            interactive: false
        }
    }

    Rectangle {
        id: itemBgBorder
        anchors.fill: parent
        border.color: hovered ? highlightColor : mediaStatusRole && mediaStatusRole != "Online" ? "red" : "transparent"
        border.width: 1
        color: "transparent"
    }
}
// SPDX-License-Identifier: Apache-2.0
import QtQuick




import QtQuick.Layouts
import QuickFuture 1.0

import xStudio 1.0

import xstudio.qml.session 1.0
import xstudio.qml.helpers 1.0
import xstudio.qml.models 1.0
import xstudio.qml.viewport 1.0

import "."
import "./delegates"
import ".."
import "../functions"
import "../widgets"

XsGridView {

    id: mediaList

    cellWidth: cellSize
    cellHeight: cellWidth*9/16
    clip: true
    cacheBuffer: 80
    boundsBehavior: Flickable.StopAtBounds

    delegate: XsMediaGridItemDelegate {
        Layout.preferredWidth: 40
        // property var media_item_model_index: helpers.makePersistent(theSessionData.index(index, 0, mediaListModelData.rootIndex))
    }


    PropertyAnimation{
        id: autoScrollAnimator
        target: mediaList
        properties: "contentY"
        duration: 100
    }
    // here we auto-scroll the list so that the on-screen media is visible in
    // the panel
    property var onScreenMediaUuid: currentPlayhead.mediaUuid
    onOnScreenMediaUuidChanged: autoScrollToOnScreenMedia()
    property var playheadPlayingOrScrubbing: currentPlayhead.playing || currentPlayhead.scrubbingFrames
    onPlayheadPlayingOrScrubbingChanged: autoScrollToOnScreenMedia()

    function autoScrollToOnScreenMedia() {

        if (playheadPlayingOrScrubbing || !visible) return

        // what row is the on-screen media?
        var row = mediaListModelData.getRowWithMatchingRoleData(onScreenMediaUuid, "actorUuidRole")

        return autoScrollToRow(row)
    }

    function autoScrollToSelectedMedia() {
        if (visible && mediaSelectionModel.selectedIndexes.length) {
            var row = mediaSelectionModel.selectedIndexes[0].row
            return autoScrollToRow(row)
        }
    }

    function autoScrollToRow(row) {
        if (row == -1) return

        var num_cols = Math.floor(width/cellWidth) > 0 ? Math.floor(width/cellWidth) : 1
        // what is the Y coordinate of the media item within the media list?
        var mid = cellHeight*Math.floor(row/num_cols) + cellHeight/2 + originY

        // already within visible bounds?
        if (mid > contentY && mid < (contentY+mediaList.height) || mediaList.height == 0) return

        autoScrollAnimator.to = Math.max(originY, Math.min(mid - mediaList.height/2, mediaList.contentHeight - mediaList.height))
        autoScrollAnimator.running = true
    }

    Connections {
        target: appWindow
        enabled: visible
        function onFrameSelectedMedia() {
            autoScrollToSelectedMedia()
        }
    }

    XsLabel {
        anchors.fill: parent
        visible: !mediaList.count
        text: 'Click the "+" button or drop files/folders here to add Media'
        color: XsStyleSheet.hintColor
        font.pixelSize: XsStyleSheet.fontSize*1.2
        font.weight: Font.Medium
    }


    /**************************************************************
    MOUSEAREA
    ****************************************************************/

    XsMediaListMouseArea {
        id: mouseArea
        anchors.fill: parent
        // this margin ensures that this mousearea doesn't steal mouse events
        // from the scrollbar
        anchors.rightMargin: 12
    }
    property alias mouseArea: mouseArea


    /**************************************************************
    DRAG & DROP
    ****************************************************************/

    property var dragTargetIndex
    property real itemRowHeight: rowHeight

    property alias drag_drop_handler: drag_drop_handler

    XsDragDropHandler {

        id: drag_drop_handler
        dragSourceName: "MediaList"
        dragData: mediaSelectionModel.selectedIndexes

        onIsDragTargetChanged: {
            if (!isDragTarget) {
                scrollUp.cancel()
                scrollDown.cancel()
            }
        }

        onDragged: (mousePosition, source, data) => {
            computeTargetDropIndex(mousePosition.x, mousePosition.y, source, data)
            autoScroll(mousePosition.y)
        }

        onDragEnded: {
            if (dragTargetIndex != undefined && dragTargetIndex.valid) {
                mediaList.itemAtIndex(dragTargetIndex.row).isDragTarget = false
            }
            dragTargetIndex = undefined

            scrollUp.cancel()
            scrollDown.cancel()
        }

        onDragExited: {
            if (dragTargetIndex != undefined && dragTargetIndex.valid) {
                mediaList.itemAtIndex(dragTargetIndex.row).isDragTarget = false
            }
            dragTargetIndex = undefined

            scrollUp.cancel()
            scrollDown.cancel()
        }            

        onDropped: (mousePosition, source, data) => {
            scrollUp.cancel()
            scrollDown.cancel()

            var idx = dragTargetIndex
            if (idx == undefined || !idx.valid) {
                idx = mediaListModelDataRoot
                if (idx == undefined || !idx.valid) {
                    idx = theSessionData.createPlaylist(theSessionData.getNextName("Drag Drop {}"))
                } else {
                    idx = idx.parent // mediaListModelDataRoot is the 'MediaList' underneath a Playist, Subset etc.
                }
            } else {
                mediaList.itemAtIndex(dragTargetIndex.row).isDragTarget = false
            }

            if (source == "External URIS") {

                Future.promise(
                    theSessionData.handleDropFuture(
                        Qt.CopyAction,
                        {"text/uri-list": data},
                        idx)
                ).then(function(quuids){
                    if (idx) mediaSelectionModel.selectNewMedia(idx, quuids)
                })

                dragTargetIndex = undefined
                return

            } else if (source == "External JSON") {

                Future.promise(
                    theSessionData.handleDropFuture(
                        Qt.CopyAction,
                        data,
                        idx)
                ).then(function(quuids){
                    if (idx) mediaSelectionModel.selectNewMedia(idx, quuids)
                })

                dragTargetIndex = undefined
                return
            }

            if (!dragTargetIndex) return

            if (dragSourceName == "MediaList") {
                // selection being dropped from a media list. 'data' should be
                // a list of model indeces

                // are these indeces from the same list as our list here?
                if (data.length && data[0].parent == mediaListModelDataRoot) {
                    // do a move rows
                    beforeMoveContentY = contentY
                    theSessionData.moveRows(
                        data,
                        dragTargetIndex.row,
                        dragTargetIndex.parent.parent
                        )
                    dragTargetIndex = undefined
                }
            }
        }

    }


    function isInSelection(idx) {
        return mediaSelectionModel.selectedIndexes.includes(mediaListModelData.rowToSourceIndex(idx))
    }

    function computeTargetDropIndex(dropCoordX, dropCoordY, source, data) {

        var oldDragTarget = dragTargetIndex

        if (dropCoordY < 0 || dropCoordY > height) {
            dragTargetIndex = undefined
            if (oldDragTarget) {
                mediaList.itemAtIndex(oldDragTarget.row).isDragTarget = false
            }
            return
        }

        var idx = mediaList.indexAt(dropCoordX, dropCoordY + contentY)
        if (idx != -1) {
            // var y = mediaList.mapToItem(mediaList.itemAtIndex(idx), 10, dropCoordY).y
            // if (y > itemRowHeight/2 && idx < (mediaList.count-1)) {
            //     idx = idx+1
            // }

            // the index that we are going to drop items into cannot
            // be one of the selected items. Find the nearest unselected
            // index
            if (source == "MediaList" &&
                data.length && data[0].parent == mediaListModelDataRoot &&
                isInSelection(idx)) {

                dragTargetIndex = undefined

            } else if (mediaList.itemAtIndex(idx)) {
                mediaList.itemAtIndex(idx).isDragTarget = true
                dragTargetIndex = mediaList.itemAtIndex(idx).modelIndex()
            }

        } else {
            dragTargetIndex = undefined
        }

        if (oldDragTarget && oldDragTarget != dragTargetIndex) {
            if (mediaList.itemAtIndex(oldDragTarget.row)) {
                mediaList.itemAtIndex(oldDragTarget.row).isDragTarget = false
            }
        }

    }

    // When we do a moveRows, the list view resets contentY to zero. Annoying.
    // So here we try and preserve the scrolled position in that case
    property real beforeMoveContentY: 0
    onContentYChanged: {
        if (contentY == 0) {
            // check if this is a reset we want to undo
            if (beforeMoveContentY != 0) {
                contentY = beforeMoveContentY
                beforeMoveContentY = 0
            }
        }
    }

    property var autoScrollVelocity: 200
    function autoScroll(mouseY) {
        if ((height-mouseY) < 0 || mouseY < 0) {
            scrollUp.cancel()
            scrollDown.cancel()
        } else if ((height-mouseY) < 60) {
            scrollUp.cancel()
            scrollDown.run()
        } else if (mouseY < 60) {
            scrollDown.cancel()
            scrollUp.run()
        } else if (scrollUp.running) {
            scrollUp.cancel()
        } else if (scrollDown.running) {
            scrollDown.cancel()
        }
    }

    SmoothedAnimation {
        id: scrollDown
        target: mediaList;
        properties: "contentY";
        velocity: autoScrollVelocity
        to: mediaList.count*itemRowHeight - mediaList.height + originY
        function cancel() {
            if (running) stop()
        }
        function run() {
            if (!running && mediaList.contentY < (mediaList.count*itemRowHeight - mediaList.height + originY)) start()
        }
    }

    SmoothedAnimation {
        id: scrollUp
        target: mediaList;
        properties: "contentY";
        velocity: autoScrollVelocity
        to: originY
        function cancel() {
            if (running) stop()
        }
        function run() {
            if (!running && mediaList.contentY > originY) start()
        }
    }

    XsMediaScrollKeeper {
        prefix: "G"
    }
}

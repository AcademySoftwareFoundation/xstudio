// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQml.Models
import QtQml

import QuickFuture 1.0
import QuickPromise 1.0

import xStudio 1.0
import xstudio.qml.models 1.0
import xstudio.qml.session 1.0
import xstudio.qml.helpers 1.0
import xstudio.qml.viewport 1.0

import "./quickview/"
import "../utility/"
import "./menus/help_menu" // for XsReleaseNotes

ApplicationWindow {

    id: appWindow
    visible: false
    color: "#000000"
    title: (sessionPathNative ? (theSessionData.modified ? sessionPathNative + " - modified": sessionPathNative) : "xSTUDIO")
    objectName: "xstudio_main_window"
    minimumWidth: 150
    minimumHeight: 100

    property var window_name: "main_window"

    FontLoader {id: fontInter; source: "qrc:/assets/fonts/Inter-Regular.ttf"}
    FontLoader {id: fontVera; source: "qrc:/assets/fonts/VeraMono.ttf"}

    XsPanelsLayoutModel {

        id: ui_layouts_model
        property var root_index: ui_layouts_model.index(-1, -1)
        onJsonChanged: {
            var idx = ui_layouts_model.searchRecursive(window_name, "window_name")
            if (layoutBar.selected_layout == -1) {
                layoutBar.selected_layout = ui_layouts_model.get(idx, "current_layout")
            }
            root_index = idx
            appWindow.x = ui_layouts_model.get(ui_layouts_model.root_index, "position_x")
            appWindow.y = ui_layouts_model.get(ui_layouts_model.root_index, "position_y")
            appWindow.width = ui_layouts_model.get(ui_layouts_model.root_index, "width")
            appWindow.height = ui_layouts_model.get(ui_layouts_model.root_index, "height")
            numLayouts = ui_layouts_model.rowCount(root_index)
            visible = true
        }
        property var numLayouts: 0

    }

    onClosing: (close)=> {
        close.accepted = false
        file_functions.quitWithCheck()
    }


    XsPreference {
        id: bufferedUIDelay
        path: globalStoreModel ? "/core/playhead/remote_desktop_optimisation_delay" : ""
    }
    Timer {
        id: bufferedUITimer
        interval: bufferedUIDelay.value != undefined ? bufferedUIDelay.value : 0
        running: false
        repeat: false

    }
    property alias bufferedUITimer: bufferedUITimer

    XsPreference {
        id: __tabsVisibility
        index: globalStoreModel.searchRecursive("/ui/qml/tabs_visibility", "pathRole")
    }

    property alias tabsVisibility: __tabsVisibility.value
    property var layoutName: layoutBar.current_layout_index.valid ? ui_layouts_model.get(layoutBar.current_layout_index, "layout_name") : ""
    property var lastNonPresentLayout: "Review"
    onLayoutNameChanged: {
        if (layoutName != "Present") {
            lastNonPresentLayout = layoutName
        }
    }
    function setLayoutName(name) {
        
        var idx = ui_layouts_model.searchRecursive(name || "Review", "layout_name", ui_layouts_model.root_index)
        if (idx.valid) {
            layoutBar.selected_layout = idx.row
        } else if (layoutBar.current_layout_index.row > 0) {
            layoutBar.selected_layout = layoutBar.current_layout_index.row-1
        } else if (layoutBar.current_layout_index.model.rowCound(layoutBar.current_layout_index.parent)) {
            layoutBar.selected_layout = layoutBar.current_layout_index.row+1
        }
    }

    // Bring the first tab showing panel type 'viewName' (e.g. "Viewport") to
    // the front of its tab strip in the current layout. Returns false if the
    // layout has no such tab.
    function selectPanelTab(viewName) {
        var idx = ui_layouts_model.searchRecursive(viewName, "tab_view", layoutBar.current_layout_index)
        if (!idx.valid) return false
        return ui_layouts_model.set(idx.parent, idx.row, "current_tab")
    }

    XsPreference {
        id: __present_fullscreen
        path: "/ui/qml/present_fullscreen"
    }
    property alias present_fullscreen: __present_fullscreen.value
    property bool current_fullscreen: visibility === Window.FullScreen

    function togglePresentationMode() {
        if (layoutName == "Present") {
            setLayoutName(lastNonPresentLayout)
            if (present_fullscreen && !current_fullscreen)
                setFullscreen(false)
        } else {
            setLayoutName("Present")
            if (present_fullscreen)
                setFullscreen(true)
        }
    }

    // if we want to show a pop-up in a particular place, we need to work out
    // the pop-up coordinates relative to it's parent. This can be a bit awkward
    // if we are doing it relative to some button that is not the parent of
    // the pop-up. This convenience function makes that easy ... it also makes
    // sure menus don't get placed so they go outside the application window
    function repositionPopupMenu(menu, refItem, refX, refY, altRightEdge) {

        var global_pos = refItem.mapToItem(
            appWindow.contentItem,
            refX,
            refY
            )

        if (altRightEdge !== undefined) {

            // altRightEdge allows us to position a pop-up to the left of
            // its parent menu, if the pop-up would otherwise go outside the
            // right edge of the window
            var global_pos_alt = refItem.mapToItem(
                appWindow.contentItem,
                altRightEdge,
                refY
                )

            if ((global_pos.x+menu.width) > appWindow.width) {
                global_pos.x = global_pos_alt.x-menu.width
            }
        }
        global_pos.x = Math.min(appWindow.contentItem.width-menu.width, global_pos.x)
        global_pos.y = Math.min(appWindow.contentItem.height-menu.height, global_pos.y)

        var parent_pos = appWindow.contentItem.mapToItem(
            menu.parent,
            global_pos
            )

        menu.x = parent_pos.x
        menu.y = parent_pos.y

        // Some popups are shown with an explicit call to this function so it
        // can be accurately positioned in some widget (like a button that is
        // not the popup parent). Others are shown with just 'visible = true'.
        // For the former case, we use the 'repositioned' property to prevent
        // this function getting called a second time (see XsPopup.qml) when
        // we set visible to true here
        if (typeof menu.repositioned === "boolean") {
            menu.repositioned = true
            menu.visible = true
        } else {
            menu.visible = true
        }

    }

    function checkMenuYPosition(refItem, h, refX, refY) {
        var ypos = refItem.mapToItem(
            appWindow.contentItem,
            refX,
            refY
            ).y
        return Math.max((ypos+h)-appWindow.contentItem.height, 0)
    }

    function maxMenuHeight(origMenuHeight) {
        // limit the maximum menu size to 80% of the height of the window
        // itself as long as the menu is less than 66% of the window height.
        // This meeans that you don't get a menu that is shortened by 2 pixels
        if (origMenuHeight > appWindow.contentItem.height*0.8) {
            return appWindow.contentItem.height*0.6
        }
        return origMenuHeight
    }

    onXChanged: {
        ui_layouts_model.set(ui_layouts_model.root_index, x, "position_x")
    }

    onYChanged: {
        ui_layouts_model.set(ui_layouts_model.root_index, y, "position_y")
    }

    onWidthChanged: {
        ui_layouts_model.set(ui_layouts_model.root_index, width, "width")
    }

    onHeightChanged: {
        ui_layouts_model.set(ui_layouts_model.root_index, height, "height")
    }

    property var preFullScreenVis: visibility
    property rect preFullScreenGeo: Qt.rect(x, y, width, height)

    function setFullscreen(fullscreen) {
        if (fullscreen == (visibility === Window.FullScreen))
            return;
        if (fullscreen) {
            preFullScreenGeo.x = x
            preFullScreenGeo.y = y
            preFullScreenGeo.width = width
            preFullScreenGeo.height = height
            preFullScreenVis = visibility
            visibility = Window.FullScreen
        } else {
            visibility = preFullScreenVis
            x = preFullScreenGeo.x
            y = preFullScreenGeo.y
            width = preFullScreenGeo.width
            height = preFullScreenGeo.height
        }
    }

    function toggleFullscreen() {
        const fullscreen = visibility !== Window.FullScreen;
        setFullscreen(fullscreen)
        current_fullscreen = fullscreen
    }

    /*****************************************************************
     *
     * This captures any keyboard input and forwards to the last viewport
     * to become visible or the last viewport which the mouse has entered.
     * Hotkeys are all handled by the viewport
     *
     ****************************************************************/
    XsHotkeyArea {
        id: hotkey_area
        anchors.fill: parent
        context: "applicationWindow"
        focus: true
    }

    XsHotkeysInfo {
        id: hotkeysModel
    }
    property alias hotkeysModel: hotkeysModel

    XsHotkey {
        id: notes_panel_hotkey
        sequence: "N"
        name: "Show/Hide Notes Panel"
        description: "Makes the Notes pop-out panel show/hide itself"
        context: "any"
    }

    XsHotkey {
        id: fullscreen_hotkey
        sequence: "Ctrl+F"
        name: "Full Screen"
        description: "Makes the window go fullscreen"
        context: "any"
        onActivated: {
            toggleFullscreen()
        }
    }

    XsHotkey {
        id: presentation_mode_hotkey
        sequence: "Tab"
        name: "Presentation Mode"
        description: "Toggles in/out of presentation mode"
        context: "any"
        onActivated: {
            appWindow.togglePresentationMode()
        }
    }

    Repeater {
        model: ui_layouts_model.numLayouts
        Item{
            XsHotkey {
                sequence: "F"+(ui_layouts_model.numLayouts-index)
                name: "Open Layout " + ui_layouts_model.get(ui_layouts_model.index(index, 0, ui_layouts_model.root_index), "layout_name")
                description: "Switches to the specified layout"
                context: "any"
                onActivated: {
                    layoutBar.selected_layout = index
                }
            }
        }
    }

    // Use the Escape key as a global reset-to-home by doing the following:
    //   - stopping playback
    //   - exiting presentation mode if active
    //.  - exiting fullscreen if not in presentation mode
    //   - making the viewed container the inspected container
    //   - resetting the compare mode to the default for viewed container type
    //   - soloing the selection to just the single hero selected media item
    //   - re-activating pinned-source mode if in a timeline
    XsHotkey {
        id: escape_hotkey
        sequence: "Escape"
        name: "Escape"
        description: "Escape out of multi-selection, compare-mode, and presentation."
        context: "any"

        onActivated: (context)=> {
            currentPlayhead.playing = false

            if (appWindow.layoutName == "Present")
                appWindow.togglePresentationMode()
            //else if (fullscreen)
            //    fullscreen = false

            currentMediaContainerIndex = viewportCurrentMediaContainerIndex
            mediaSelectionModel.soloSelection()

            const type = viewedMediaSetProperties.values.typeRole
            if (type === "Playlist") {
                currentPlayhead.compareMode = playlist_default_compare[0] || "A/B"
            } else if (type === "Subset") {
                currentPlayhead.compareMode = subset_default_compare[0] || "A/B"
            } else if (type === "Contact Sheet") {
                currentPlayhead.compareMode = contact_sheet_default_compare[0] || "Grid"
            } else if (type === "Timeline") {
                currentPlayhead.compareMode = timeline_default_compare[0] || "Off"
                currentPlayhead.pinnedSourceMode = true
            }

            // reset viewports
            studio.resetViewports()
        }

        XsPreference {
            id: __subset_default_compare
            path: "/core/playhead/subset_default_compare"
        }
        property alias subset_default_compare: __subset_default_compare.value

        XsPreference {
            id: __contact_sheet_default_compare
            path: "/core/playhead/contact_sheet_default_compare"
        }
        property alias contact_sheet_default_compare: __contact_sheet_default_compare.value

        XsPreference {
            id: __timeline_default_compare
            path: "/core/playhead/timeline_default_compare"
        }
        property alias timeline_default_compare: __timeline_default_compare.value

        XsPreference {
            id: __playlist_default_compare
            path: "/core/playhead/playlist_default_compare"
        }
        property alias playlist_default_compare: __playlist_default_compare.value
    }



    // Implement the selectUp/selectDown hotkeys up here to to allow them
    // to work globally without triggereing double events.

    signal frameSelectedMedia()

    XsHotkey {
        sequence: "Shift+Up"
        name: "Extend/contract media selection upwards"
        description: "Extends media selection from the top upwards, or shrinks it from the bottom upwards depending on the direction of the selection."
        context: "any"
        onActivated: (context)=> {
            currentMediaContainerIndex = viewportCurrentMediaContainerIndex
            selectUp()
            frameSelectedMedia()
        }
        componentName: "Media List"
    }

    XsHotkey {
        sequence: "Shift+Down"
        name: "Extend/contract media selection downwards"
        description: "Extends media selection from the bottom downwards, or shrinks it from the top downwards depending on the direction of the selection."
        context: "any"
        onActivated: (context)=> {
            currentMediaContainerIndex = viewportCurrentMediaContainerIndex
            selectDown()
            frameSelectedMedia()
        }
        componentName: "Media List"
    }

    function selectUp() {

        let num_selected = mediaSelectionModel.selectedIndexes.length
        if (!num_selected) return;

        let min_row = 1000000
        let max_row = -1000000
        for (let i = 0; i < mediaSelectionModel.selectedIndexes.length; i++) {
            let row = mediaSelectionModel.selectedIndexes[i].row
            min_row = Math.min(row, min_row)
            max_row = Math.max(row, max_row)
        }

        let first_selected_row = mediaSelectionModel.selectedIndexes[0].row
        let last_selected_row = mediaSelectionModel.selectedIndexes[num_selected-1].row

        let parent = mediaSelectionModel.selectedIndexes[0].parent;
        let selection = []

        if (last_selected_row <= first_selected_row) {
            if (min_row <= 0)
                return;
            // extend up
            for (let i = max_row; i >= min_row-1; --i) {
                selection.push(mediaListModelData.rowToSourceIndex(i))
            }
        } else {
            // shrink up
            for (let i = min_row; i <=  max_row-1; ++i) {
                selection.push(mediaListModelData.rowToSourceIndex(i))
            }
        }            

        mediaSelectionModel.select(
            helpers.createItemSelection(selection),
            ItemSelectionModel.ClearAndSelect)
    }

    function selectDown() {

        let num_selected = mediaSelectionModel.selectedIndexes.length
        if (!num_selected) return;

        let min_row = 1000000
        let max_row = -1000000
        for (let i = 0; i < mediaSelectionModel.selectedIndexes.length; i++) {
            let row = mediaSelectionModel.selectedIndexes[i].row
            min_row = Math.min(row, min_row)
            max_row = Math.max(row, max_row)
        }

        let first_selected_row = mediaSelectionModel.selectedIndexes[0].row
        let last_selected_row = mediaSelectionModel.selectedIndexes[num_selected-1].row

        let parent = mediaSelectionModel.selectedIndexes[0].parent;
        let selection = []

        if (last_selected_row >= first_selected_row) {
            if (max_row >= parent.model.rowCount(parent)-1)
                return
            // extend down
            for (let i = min_row; i <= max_row+1; ++i) {
                selection.push(mediaListModelData.rowToSourceIndex(i))
            }
        } else {
            // shrink down
            for (let i = max_row; i >= min_row+1; --i) {
                selection.push(mediaListModelData.rowToSourceIndex(i))
            }
        }            

        mediaSelectionModel.select(
            helpers.createItemSelection(selection),
            ItemSelectionModel.ClearAndSelect)
    }

    property alias presentation_mode_hotkey: presentation_mode_hotkey
    property alias fullscreen_hotkey: fullscreen_hotkey


    // add hotkeys for setting flag colours on currently viewed media
    Repeater {
        model: flagColours.length
        Item {
            XsHotkey {
                sequence: "Ctrl+Alt+" + index
                name: "Set flag #" + index + ": " + flagColours[index].name
                description: "Set flag #" + index + ": " + flagColours[index].name
                context: "any"
                componentName: "Media List"

                onActivated: {
                    var media_idx = theSessionData.searchRecursive(
                        currentPlayhead.mediaUuid, "actorUuidRole", viewportCurrentMediaContainerIndex)
                    theSessionData.set(media_idx, flagColours[index].colour, "flagColourRole")
                }
            }
        }
    }

    /*****************************************************************
     *
     * This item provides methods for simple dialogs. We instantiate
     * it here and make is available in the context so we can easily
     * make standard dialogs wherever we want
     *
     ****************************************************************/
    XsDialogHelpers {
        id: dialogHelpers
        z: -1000

        anchors.fill: parent
    }
    property alias dialogHelpers: dialogHelpers

    /*****************************************************************
     *
     * The sessionData entry is THE entry point to xstudio's backend
     * data. Most of the session state can be reached through this
     * 2D tree of data. Developers need to know about how QAbstractItemModel
     * c++ class works in the QML layer to understand how we index
     * into the sessionData object and use it as a model at different
     * levels to instance UI elements to display all information about playlists,
     * media, timelines, playheads and so-on.
     *
     ****************************************************************/
    XsSessionData {
        id: sessionData
        sessionActorAddr: studio.sessionActorAddr
    }

    /*****************************************************************
     *
     * The XsConformTool provides entry points to the xSTUDIO conform
     * engine for automatically loading media into an existing timeline
     * edit based on media metadata. For a plugin to use this feature
     * it will need to call appWindow.createConformTool()
     *
     ****************************************************************/
    Loader {
        id: conform_tool_loader
    }
    Component {
        id: conform_tool_component
        XsConformTool {
        }
    }

    property var conformTool__
    function conformTool() {
        createConformTool()
        return conformTool__
    }

    function createConformTool() {
        if (!conformTool__) {
            conform_tool_loader.sourceComponent = conform_tool_component
            conformTool__ = conform_tool_loader.item
        }
    }

    // inhibit screensaver on playback
    Connections {
        target: sessionData.current_playhead
        function onPlayingChanged() {
            if(sessionData.current_playhead.playing)
                Future.promise(helpers.inhibitScreenSaverFuture()).then(function(result){})
            else
                Future.promise(helpers.inhibitScreenSaverFuture(false)).then(function(result){})
        }
   }
    XsPreference {
        id: stopPlaybackOnMinimise
        path: "/ui/qml/stop_playing_when_not_visible"
    }

    // pause playback on minimise
    onVisibilityChanged: (visibility)=> {
        if (visibility === Window.Minimized || visibility === Window.Hidden) {
            if (stopPlaybackOnMinimise.value) {
                sessionData.current_playhead.playing = false
            }
            // we must still disable screensaver inhibition if xstudio goes
            // offscreen otherwise security lock-out on user inactivity won't
            // happen while xstudio continues to play in the background
            Future.promise(helpers.inhibitScreenSaverFuture(false)).then(function(result){})
        } else if (sessionData.current_playhead.playing) {
                Future.promise(helpers.inhibitScreenSaverFuture()).then(function(result){})
        }

        // track the fullscreen state if we present in fullscreen
        // but currently are not in presentation mode so that we
        // know what state to return to after leaving presentation
        if (present_fullscreen && layoutName !== "Present" &&
            (visibility === Window.FullScreen ||
             visibility === Window.Windowed ||
             visibility === Window.Maximized)) {
            current_fullscreen = (visibility === Window.FullScreen)
        }
    }

    // Makes these important global items visible in child contexts
    property alias theSessionData: sessionData.session
    property alias sessionSelectionModel: sessionData.sessionSelectionModel
    property alias globalStoreModel: sessionData.globalStoreModel
    property alias mediaSelectionModel: sessionData.mediaSelectionModel
    property alias playlistsModelData: sessionData.playlistsModelData
    property alias currentMediaContainerIndex: sessionData.currentMediaContainerIndex
    property alias viewportCurrentMediaContainerIndex: sessionData.viewportCurrentMediaContainerIndex
    property alias inspectedMediaSetProperties: sessionData.inspectedMediaSetProperties
    property alias viewedMediaSetProperties: sessionData.viewedMediaSetProperties
    property alias currentPlayhead: sessionData.current_playhead
    property alias callbackTimer: sessionData.callbackTimer
    property alias viewsModel: sessionData.viewsModel
    property alias popoutWindowsModel: sessionData.popoutWindowsModel
    property alias orderedPopoutWindowsModel: orderedPopoutWindowsModel
    property alias sessionProperties: sessionData.sessionProperties
    property alias embeddedPython: sessionData.embeddedPython
    property alias bookmarkModel: sessionData.bookmarkModel
    property alias currentOnScreenMediaData: sessionData.currentOnScreenMediaData
    property alias currentOnScreenMediaSourceData: sessionData.currentOnScreenMediaSourceData
    property alias uiLayoutsModel: ui_layouts_model
    property alias singletonsModel: sessionData.singletonsModel
    property alias playlistsPanelBarExtraWidgets: sessionData.playlistsPanelBarExtraWidgets
    property alias mediaListModelData: sessionData.mediaListModelData
    property alias mediaListModelDataRoot: sessionData.mediaListModelDataRoot
    property alias mediaListSearchString: sessionData.mediaListSearchString

    property var sessionPath: sessionProperties.values.pathRole
    property var sessionPathNative: sessionPath ? helpers.pathFromURL(sessionPath) : ""

    property var child_dividers: []

    property var layouts_model
    property var layouts_model_root_index

    XsFileFunctions {
        id: file_functions
    }
    property alias file_functions: file_functions

    XsPreference {
        id: __media_flags
        path: "/core/session/media_flags"
    }
    property alias flagColours: __media_flags.value

    ColumnLayout {

        anchors.fill: parent
        spacing: 0

        Item {

            id: menuBarLayout
            Layout.fillWidth: true
            //height: XsStyleSheet.menuHeight*menuBarLayout.opacity
            Layout.preferredHeight: XsStyleSheet.menuHeight*menuBarLayout.opacity
            visible: opacity != 0.0
            Behavior on opacity {
                NumberAnimation{ duration: 150 }

                // kenmcgaugh: disable opacity animation when presenting fullscreen
                // since it causes the full-screen transition to feel janky
                enabled: !present_fullscreen
            }

            XsGradientRectangle{
                anchors.fill: parent
            }

            RowLayout {

                anchors.fill: parent

                XsMainMenuBar {
                    id: menuBar
                    Layout.fillHeight: true
                    Layout.fillWidth: true
                }

                XsLayoutModeBar {
                    id: layoutBar
                    layouts_model: ui_layouts_model
                    layouts_model_root_index: ui_layouts_model.root_index
                    Layout.fillHeight: true
                }
            }
        }

        Item {

            Layout.fillWidth: true
            Layout.fillHeight: true

            // This repeater actually instanciates the layouts.
            Repeater {
                model: layouts_top_level
            }
        }
    }

    // this DelegateModel is set-up to load the layouts. A layout is only
    // loaded when it becomes selected for the first time.
    DelegateModel {

        id: layouts_top_level
        model: ui_layouts_model
        rootIndex: ui_layouts_model.root_index

        delegate:
            Loader {
                anchors.fill: parent
                Component {
                    id: panel_component
                    XsSplitPanel {
                        id: root_panel
                        panels_layout_model: ui_layouts_model
                        panels_layout_model_index: ui_layouts_model.index(index, 0, ui_layouts_model.root_index)
                        visible: panels_layout_model_index == layoutBar.current_layout_index

                    }
                }
                property var v: index == layoutBar.current_layout_index.row && !layoutBar.movingLayout
                visible: index == layoutBar.current_layout_index.row
                onVChanged: {
                    if (v && layout_name != undefined && sourceComponent == undefined) {
                        // load the panel
                        sourceComponent = panel_component
                    }
                }

            }
    }

    Component.onCompleted: {

        viewsModel.register_view("qrc:/application/panels/playlists/XsPlaylists.qml", "Playlists", 1.0)
        viewsModel.register_view("qrc:/application/panels/media/XsMediaPanel.qml", "Media", 2.0)
        viewsModel.register_view("qrc:/application/panels/viewport/XsViewportPanel.qml", "Viewport", 3.0)
        viewsModel.register_view("qrc:/application/panels/timeline/XsTimelinePanelParent.qml", "Timeline", 4.0)
        viewsModel.register_view("divider", "divider", 5.0)
        // grading = 6.0
        // annotation = 7.0
        viewsModel.register_view("qrc:/application/panels/notes/XsNotesView.qml", "Notes", 8.0)
        viewsModel.register_view("divider", "divider", 9.0)
        viewsModel.register_view("qrc:/application/panels/python/XsPythonPanel.qml", "Python", 10.0)
        viewsModel.register_view("qrc:/application/panels/log/XsLogPanel.qml", "Log", 11.0)
        if (webEngineAvailable) {
            viewsModel.register_view("qrc:/application/panels/webbrowser/XsWebBrowserPanel.qml", "Web Browser", 12.0)
        }

        popoutWindowsModel.register_popout_window(
            "Notes",
            "qrc:/application/panels/notes/XsNotesView.qml",
            "qrc:/icons/sticky_note.svg",
            1.0,
            "",
            notes_panel_hotkey.uuid)


        singletonsModel.register_singleton_qml("qrc:application/panels/notes/XsNotesSingleton.qml")

        // Now the main window is complete, we can load video output plugins
        studio.loadVideoOutputPlugins()

        // This needs to be initialised here for some reason
        current_fullscreen = visibility === Window.FullScreen
    }

    // here we instance 'singleton' items that may or may not be provided
    // with the 'views'. A view might want to fiddle with and/or add to
    // the menu models to inject menu items in menus other than its local
    // ones. Similarly a view might want to declare its hotkeys just once
    // so that they can be invoked at the app level without each instance
    // of a view being involved.
    // The place to do this is in its singleton item as doing it in views is
    // problematic as a there may be multiple instances of any given view.
    Repeater {
        model: DelegateModel {
            model: singletonsModel
            delegate: Item {
                id: parent_item
                property var dynamic_widget
                property var source__: source
                onSource__Changed: {
                    if (!source) return
                    if (source.endsWith(".qml")) {
                        let component = Qt.createComponent(source)
                        if (component.status == Component.Ready) {
                            dynamic_widget = component.createObject(
                                parent_item, {})
                        } else {
                            console.log("Couldn't load singleton qml file.", component, component.errorString())
                        }
                    } else {
                        dynamic_widget = Qt.createQmlObject(source, parent_item)
                    }
                }
                function xstudio_callback(data) {
                    helpers.moduleCallback(actor_address, data)
                }
            }
        }
    }

    /*****************************************************************
     *
     * Floating Panel Window Management (e.g. notes, grading tools
     * that are activated via buttons in top left shelf on viewport)
     *
     ****************************************************************/

    XsPreference {
        path: "/ui/qml/floating_panel_window_positions"
        id: __floating_window_positions
    }
    property alias floating_window_positions: __floating_window_positions.value

    XsFilterModel {
        id: orderedPopoutWindowsModel
        sourceModel: popoutWindowsModel
        sortRoleName: "button_position"
        sortAscending: true
        onSourceModelChanged: {
            sortRoleName = "button_position"
        }
    }

    Repeater {
        model: orderedPopoutWindowsModel
        Item {
            property var isActive: window_is_visible
            onIsActiveChanged: {
                if (isActive) {
                    popout_loader.sourceComponent = popout
                    popout_loader.item.visible = true
                } else if (popout_loader.item) {
                    popout_loader.item.visible = false
                }
            }
            Component {
                id: popout

                XsFloatingViewWindow {
                    name: view_name
                    content_qml: view_qml_source
                }
            }

            Loader {
                id: popout_loader
            }
        }
    }

    /*****************************************************************
     *
     * 'Pop-out' viewer management
     *
     ****************************************************************/

    Component {
        id: popout
        XsPopoutViewerWindow {
            palette: appWindow.palette
        }
    }

    Loader {
        id: popout_loader
    }

    function toggle_popout_viewer() {
        if (popout_loader.sourceComponent == undefined) {
            popout_loader.sourceComponent = popout
            popout_loader.item.visible = true
        } else {
            popout_loader.item.visible = !popout_loader.item.visible
        }
    }

    function set_menu_bar_visibility(menu_bar_visible) {
        menuBarLayout.opacity = menu_bar_visible ? 1.0 : 0.0
    }

    property bool popoutIsOpen: popout_loader.item ? popout_loader.item.visible : false
    property bool isPopoutViewer: false
    property bool isQuickview: false

    // to manage quickview windows
    XsQuickViewLauncher {
        id: quick_view_launcher
    }
    property alias quick_view_launcher: quick_view_launcher

    // manage internal and external drag/drops
    property alias global_drag_drop_handler: global_drag_drop_handler
    XsGlobalDragDropHandler {
        id: global_drag_drop_handler
    }


    // Bind UI highligh colour, 'flat theme' and interface brightness to the
    // correspondin preferences
    XsPreference {
        id: __accentColour
        path: "/ui/qml/accent_color"
    }
    property var accent: __accentColour.value
    onAccentChanged: {
        XsStyleSheet.accentColor = accent
    }

    XsPreference {
        id: __flatTheme
        path: "/ui/qml/use_flat_theme"
        onValueChanged: set()
        Component.onCompleted: set()
        function set() {
            XsStyleSheet.useFlatTheme = value
        }
    }

    XsPreference {
        path: "/ui/qml/ui_brightness"
        onValueChanged: set()
        Component.onCompleted: set()
        function set() {
            if (typeof value == "number") {
                XsStyleSheet.luminance = 100.0/value
            }
        }
    }

    XsPreference {
        path: "/ui/qml/ui_text_brightness"
        onValueChanged: set()
        Component.onCompleted: set()
        function set() {
            if (typeof value == "number") {
                XsStyleSheet.textLuminance = 100.0/value
            }
        }
    }

    XsPreference {
        id: __suppressQuickview
        path: "/ui/qml/disable_quickview_windows"
    }
    property bool suppressQuickviewWindows: __suppressQuickview.value

    // For dynamic loading of QML by plugins
    XsRuntimeQMLItems {
    }

    // this auto-shows the release notes when xstudio version is higher
    // than the last time it was run
    XsReleaseNotes {
        auto_show: true
    }

}

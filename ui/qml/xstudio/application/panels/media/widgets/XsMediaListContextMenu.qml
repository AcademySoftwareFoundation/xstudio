// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Layouts
import Qt.labs.qmlmodels
// import QtQml.Models 2.12

import xStudio 1.0
import xstudio.qml.models 1.0
import xstudio.qml.viewport 1.0
import xstudio.qml.helpers 1.0
import xstudio.qml.clipboard 1.0
import QuickFuture 1.0

import "../functions/"

XsPopupMenu {
    id: btnMenu
    visible: false
    menu_model_name: "media_list_menu_"

    property var panelContext: helpers.contextPanel(btnMenu)

    /**************************************************************

    Static Menu Items (most items in this menu are added dymanically
        from the backend - e.g. PlayheadActor, Viewport classes do this)

    ****************************************************************/

    Component.onCompleted: {
        // make sure the 'Add' sub-menu appears in the correct place
        helpers.setMenuPathPosition("Select", "media_list_menu_", 10)
        helpers.setMenuPathPosition("Add Media To", "media_list_menu_", 20)

        helpers.setMenuPathPosition("Copy To Clipboard", "media_list_menu_", 70)
        helpers.setMenuPathPosition("Copy To Clipboard|Selected Column", "media_list_menu_", 3)
        helpers.setMenuPathPosition("Reveal Source", "media_list_menu_", 60)
        helpers.setMenuPathPosition("Media Settings", "media_list_menu_", 1100)
        helpers.setMenuPathPosition("Media Settings|Media Rotation", "media_list_menu_", 4)
        helpers.setMenuPathPosition("Media Actions", "media_list_menu_", 1200)
        helpers.setMenuPathPosition("Media Actions|Print", "media_list_menu_", 90)
        helpers.setMenuPathPosition("Snippet", "media_list_menu_", 1100)
        //helpers.setMenuPathPosition("Set Media Source", "media_list_menu_", 15.5)

        // need to reorder snippet menus..
        let rc = embeddedPython.mediaMenuModel.rowCount();
        for(let i=0; i < embeddedPython.mediaMenuModel.rowCount(); i++) {
            let fi = embeddedPython.mediaMenuModel.index(i, 0)
            let si = embeddedPython.mediaMenuModel.mapToSource(fi)
            let mp = si.model.get(si, "menuPathRole")
            helpers.setMenuPathPosition(mp,"media_list_menu_", 17 + ((1.0/rc)*i) )
        }
    }


    XsMenuModelItem {
        text: "All Media"
        menuItemType: "button"
        menuPath: "Select"
        menuItemPosition: 3
        menuModelName: btnMenu.menu_model_name
        hotkeyUuid: hotkey_area.select_all_hotkey.uuid
        onActivated: media_list_functions.selectAll()
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "All Offline Media"
        menuItemType: "button"
        menuPath: "Select"
        menuItemPosition: 3.2
        hotkeyUuid: hotkey_area.select_offline_hotkey.uuid
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.selectAllOffline()
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Adjusted Media"
        menuItemType: "button"
        menuPath: "Select"
        menuItemPosition: 3.3
        hotkeyUuid: hotkey_area.select_adjusted_hotkey.uuid
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.selectAllAdjusted()
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Invert Selection"
        menuItemType: "button"
        menuPath: "Select"
        menuItemPosition: 3.4
        hotkeyUuid: hotkey_area.invert_selection_hotkey.uuid
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.invertSelection()
        panelContext: btnMenu.panelContext
    }

    XsFlagMenuInserter {
        text: qsTr("Flagged Media")
        panelContext: btnMenu.panelContext
        menuModelName: btnMenu.menu_model_name
        menuPath: "Select"
        menuPosition: 3.5
        onFlagSet: media_list_functions.selectFlagged(flag)
    }

    XsMenuModelItem {
        text: "New Playlist..."
        menuPath: "Add Media To"
        menuItemPosition: 1
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.addtoNewPlaylistContext()
        hotkeyUuid: hotkey_area.add_to_new_playlist_context_hotkey.uuid
        panelContext: btnMenu.panelContext
    }


    XsMenuModelItem {
        text: "New Subset..."
        menuPath: "Add Media To"
        menuItemPosition: 2
        menuModelName: btnMenu.menu_model_name
        hotkeyUuid: hotkey_area.add_to_new_subset_hotkey.uuid
        onActivated: media_list_functions.addToNewSubsetDialog()
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "New Contact Sheet..."
        menuPath: "Add Media To"
        menuItemPosition: 3
        menuModelName: btnMenu.menu_model_name
        panelContext: btnMenu.panelContext
        onActivated: media_list_functions.addToNewContactSheetDialog()
        hotkeyUuid: hotkey_area.add_to_new_contact_sheet_hotkey.uuid
    }

    XsMenuModelItem {
        text: "New Contact Sheets..."
        menuPath: "Add Media To"
        menuItemPosition: 3.5
        menuModelName: btnMenu.menu_model_name
        panelContext: btnMenu.panelContext
        onActivated: media_list_functions.addToNewContactSheetsDialog()
        hotkeyUuid: hotkey_area.add_to_new_contact_sheets_hotkey.uuid
    }

    XsMenuModelItem {
        text: "New Sequence..."
        menuPath: "Add Media To"
        menuItemPosition: 4
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.addToNewSequenceDialog()
        hotkeyUuid: hotkey_area.add_to_new_sequence_hotkey.uuid
        panelContext: btnMenu.panelContext
    }

    XsFlagMenuInserter {
        menuPath: "Media Settings"
        text: qsTr("Media Colour")
        panelContext: btnMenu.panelContext
        menuModelName: btnMenu.menu_model_name
        menuPosition: 1
        onFlagSet: (flag, flag_text) => {
            let sindexs = mediaSelectionModel.selectedIndexes
            for(let i = 0; i< sindexs.length; i++) {
                theSessionData.set(sindexs[i], flag, "flagColourRole")

                if (flag_text)
                    theSessionData.set(sindexs[i], flag_text, "flagTextRole")
            }
        }
    }

    XsMenuModelItem {
        text: "Cycle Media Colour"
        menuPath: "Media Settings"
        menuItemPosition: -0.5
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.cycleColour(mediaSelectionModel.selectedIndexes)
        panelContext: btnMenu.panelContext
        hotkeyUuid: hotkey_area.cycle_colour_hotkey.uuid
    }
    // XsMenuModelItem {
    //     text: "TEST"
    //     menuPath: ""
    //     menuItemPosition: 2.5
    //     menuModelName: btnMenu.menu_model_name
    //     onActivated: {
    //         let mlf = 14
    //         let c = theSessionData.getTimelineVisibleClipIndexes(currentMediaContainerIndex, mediaSelectionModel.selectedIndexes[0], mlf)
    //         if(c.length)
    //             console.log(theSessionData.getTimelineFrameFromClip(c[0], mlf))
    //     }
    //     panelContext: btnMenu.panelContext
    // }

    // XsMenuModelItem {
    //     text: "De-Select All"
    //     menuPath: ""
    //     menuItemPosition: 2
    //     menuModelName: btnMenu.menu_model_name
    //     hotkeyUuid: deselect_all_hotkey.uuid
    //     onActivated: {
    //         mediaList.deselectAll()
    //     }
    //     panelContext: btnMenu.panelContext
    // }

    XsMenuModelItem {
        menuItemType: "divider"
        menuItemPosition: 40
        menuPath: ""
        menuModelName: btnMenu.menu_model_name
    }

    XsMenuModelItem {
        text: "Duplicate"
        menuPath: "Media Actions"
        menuItemPosition: 50
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.duplicate()
        hotkeyUuid: hotkey_area.duplicate_media_hotkey.uuid
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "On Disk..."
        menuPath: "Reveal Source"
        menuItemPosition: 1
        hotkeyUuid: hotkey_area.reveal_media_on_disk_hotkey.uuid
        menuModelName: btnMenu.menu_model_name
        onActivated: helpers.showURIS(mediaSelectionModel.getSelectedMediaUrl())
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        menuPath: "Copy To Clipboard"
        text: "Selected File Names"
        menuItemPosition: 1
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.copyFileNamesToClipboard()
        hotkeyUuid: hotkey_area.file_name_to_clipboard_hotkey.uuid
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        menuPath: "Copy To Clipboard"
        text: "Selected File Paths"
        menuItemPosition: 2
        menuModelName: btnMenu.menu_model_name
        hotkeyUuid: hotkey_area.file_path_to_clipboard_hotkey.uuid
        onActivated: media_list_functions.copyFilePathsToClipboard()
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        menuPath: "Copy To Clipboard"
        text: "Selected Media Names"
        menuItemPosition: 3
        menuModelName: btnMenu.menu_model_name
        hotkeyUuid: hotkey_area.media_name_to_clipboard_hotkey.uuid
        onActivated: media_list_functions.copyMediaNamesToClipboard()
        panelContext: btnMenu.panelContext
    }

    Repeater {
        model: DelegateModel {
            model:columns_root_model
            delegate: Item {
                XsMenuModelItem {
                    text: ["Image", "Notes"].includes(title) ? "" : title
                    menuPath: "Copy To Clipboard|Selected Column"
                    menuItemPosition: index
                    menuModelName: btnMenu.menu_model_name
                    panelContext: btnMenu.panelContext
                    onActivated: media_list_functions.copyColumnToClipboard(index)
                }
            }
        }
    }

    XsMenuModelItem {
        menuPath: "Copy To Clipboard"
        text: "QuickView Shell Command"
        menuItemPosition: 3.5
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.copyQuickViewToClipboard()
        hotkeyUuid: hotkey_area.quickview_to_clipboard_hotkey.uuid
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        menuPath: "Copy To Clipboard"
        text: "Email Link"
        menuItemPosition: 4
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.copyEmailLinkToClipboard()
        hotkeyUuid: hotkey_area.emaillink_to_clipboard_hotkey.uuid
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        menuItemType: "divider"
        menuItemPosition: 80
        menuPath: ""
        menuModelName: btnMenu.menu_model_name
    }


    XsMenuModelItem {
        text: "Open In QuickView"
        menuPath: ""
        menuItemPosition: 90
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.openInQuickView()
        hotkeyUuid: hotkey_area.open_in_quickview_hotkey.uuid
        panelContext: btnMenu.panelContext
    }


    /*XsMenuModelItem {
        text: "Foo"
        menuPath: "Set Media Source"
        menuItemType: "custom"
        choices: ["Moview", "EXR", "Review Proxy 1"]
        menuModelName: btnMenu.menu_model_name
        onActivated: {
            console.log("Foo")
        }
        panelContext: btnMenu.panelContext
        customMenuQml: "import xStudio 1.0; XsMediaListSwitchSourceMenu {}"

    }*/


    // XsMenuModelItem {
    //     menuItemType: "divider"
    //     menuItemPosition: 100
    //     menuPath: ""
    //     menuModelName: btnMenu.menu_model_name
    // }

    XsMenuModelItem {
        text: "Media Metadata"
        menuPath: "Media Actions|Print"
        menuItemPosition: 1
        menuModelName: btnMenu.menu_model_name
        onActivated: console.log(theSessionData.getJSON(mediaSelectionModel.selectedIndexes[0],""))
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Source Metadata"
        menuPath: "Media Actions|Print"
        menuItemPosition: 1
        menuModelName: btnMenu.menu_model_name
        onActivated: console.log(theSessionData.getJSON(mediaSelectionModel.getSourceIndex(mediaSelectionModel.selectedIndexes[0]),""))
        panelContext: btnMenu.panelContext
    }


    XsMenuModelItem {
        text: "JSON"
        menuPath: "Media Actions|Print"
        menuItemPosition: 2
        menuModelName: btnMenu.menu_model_name
        onActivated: console.log(theSessionData.get(mediaSelectionModel.selectedIndexes[0], "jsonTextRole"))
        panelContext: btnMenu.panelContext
    }


    XsMenuModelItem {
        text: "Clear Cache All"
        menuPath: "Media Actions"
        hotkeyUuid: hotkey_area.clear_cache_all_hotkey.uuid
        menuItemPosition: 10
        menuModelName: btnMenu.menu_model_name
        onActivated: studio.clearImageCache()
        panelContext: btnMenu.panelContext

    }

    XsMenuModelItem {
        text: "Clear Cache"
        hotkeyUuid: hotkey_area.clear_cache_hotkey.uuid
        menuPath: "Media Actions"
        menuItemPosition: 20
        menuModelName: btnMenu.menu_model_name
        onActivated: Future.promise(theSessionData.clearCacheFuture(mediaSelectionModel.selectedIndexes)).then(function(result){})
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Media FPS ..."
        menuPath: "Media Settings"
        menuItemPosition: 2.5
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.setMediaFPS()
        panelContext: btnMenu.panelContext
        hotkeyUuid: hotkey_area.set_media_fps_hotkey.uuid
    }

    XsMenuModelItem {
        text: "Media Pixel Aspect ..."
        menuPath: "Media Settings"
        menuItemPosition: 3
        menuModelName: btnMenu.menu_model_name
        hotkeyUuid: hotkey_area.set_media_aspect_hotkey.uuid
        onActivated: media_list_functions.setMediaAspect()
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Rename ..."
        menuItemType: "button"
        menuPath: "Media Settings"
        menuItemPosition: 5.0
        menuModelName: "media_list_menu_"
        onActivated: media_list_functions.renameMedia()
        panelContext: btnMenu.panelContext
    }

    XsModelPropertyMap {
        id: selectedMediaProperties
        index: mediaSelectionModel.selectedIndexes.length ? mediaSelectionModel.selectedIndexes[0] : undefined
    }
    property var currentMediaRotation: selectedMediaProperties.values.rotationRole

    property var rotations: [0.0, 90.0, 180.0, -90.0]
    Repeater {
        model: rotations
        Item {
            XsMenuModelItem {
                text: "" + modelData
                menuPath: "Media Settings|Media Rotation"
                menuItemPosition: index
                menuItemType: "toggle"
                menuModelName: btnMenu.menu_model_name
                isChecked: modelData == currentMediaRotation
                onActivated: media_list_functions.setMediaRotation(modelData)
                panelContext: btnMenu.panelContext
            }
        }
    }

    XsMenuModelItem {
        text: "Custom ..."
        menuPath: "Media Settings|Media Rotation"
        menuItemPosition: 10.0
        menuModelName: btnMenu.menu_model_name
        onActivated: {
            dialogHelpers.numberInputDialog(
                media_list_functions.setMediaRotation,
                "Set Custom Rotation",
                "Enter new pixel rotation (in degrees) to apply to selected media",
                currentMediaRotation,
                ["Cancel", "Set Rotation"])
        }
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Load Additional Sources"
        menuPath: "Media Actions"
        menuItemPosition: 60
        menuModelName: btnMenu.menu_model_name
        onActivated: theSessionData.gatherMediaFor(theSessionData.getPlaylistIndex(mediaSelectionModel.selectedIndexes[0]), mediaSelectionModel.selectedIndexes)
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Relink Media ..."
        menuPath: "Media Actions"
        menuItemPosition: 70
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.relinkMedia(false)
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Relink Media (Loose) ..."
        menuPath: "Media Actions"
        menuItemPosition: 71
        menuModelName: btnMenu.menu_model_name
        onActivated: media_list_functions.relinkMedia(true)
        panelContext: btnMenu.panelContext
    }

    XsMenuModelItem {
        text: "Decompose Media"
        menuToolTip: "If the selected media items are 'compound' (i.e. they have multiple media sources) then each media source within will be duplicated into a separate media item and added to the playlist."
        menuPath: "Media Actions"
        menuItemPosition: 80
        menuModelName: btnMenu.menu_model_name
        onActivated: theSessionData.decomposeMedia(mediaSelectionModel.selectedIndexes)
        panelContext: btnMenu.panelContext
    }


    XsMenuModelItem {
        menuItemType: "divider"
        menuItemPosition: 1000
        menuPath: ""
        menuModelName: btnMenu.menu_model_name
    }

    XsMenuModelItem {
        text: "Reload Selected Media"
        menuPath: "Media Actions"
        menuItemPosition: 1010
        menuModelName: btnMenu.menu_model_name
        onActivated: theSessionData.rescanMedia(mediaSelectionModel.selectedIndexes)
        panelContext: btnMenu.panelContext
        hotkeyUuid: hotkey_area.reload_selected_media_hotkey.uuid
    }

    Repeater {
        model: DelegateModel {
            model: embeddedPython.mediaMenuModel
            delegate: Item {
                XsHotkey {
                    id: hk
                    name: nameRole
                    description: nameRole
                    componentName: "Media Snippets"
                    onActivated: embeddedPython.pyEvalFile(scriptPathRole)
                    sequence: menuHotKeyRole || null
                    context: ""+btnMenu.panelContext
                }

                XsMenuModelItem {
                    hotkeyUuid: hk.uuid
                    text: nameRole
                    menuPath: "Snippet|"+menuPathRole
                    menuItemPosition: (index*0.01)+16
                    menuModelName: btnMenu.menu_model_name
                    onActivated: embeddedPython.pyEvalFile(scriptPathRole)
                    panelContext: btnMenu.panelContext
                }
            }
        }
    }


    XsMenuModelItem {
        menuItemType: "divider"
        menuItemPosition: 2000
        menuPath: ""
        menuModelName: btnMenu.menu_model_name
    }

    XsMenuModelItem {
        text: "Remove Selected"
        menuPath: ""
        menuItemPosition: 2010
        menuModelName: btnMenu.menu_model_name
        hotkeyUuid: hotkey_area.delete_selected_hotkey.uuid
        onActivated: {
            media_list_functions.deleteSelected()
        }
        panelContext: btnMenu.panelContext
    }
}

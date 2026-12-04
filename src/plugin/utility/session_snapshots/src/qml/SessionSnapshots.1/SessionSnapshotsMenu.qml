// SPDX-License-Identifier: Apache-2.0
import QtQuick


import QtQml 2.14

import QuickFuture 1.0

import xStudio 1.0
import xstudio.qml.models 1.0
import xstudio.qml.helpers 1.0
import SessionSnapshots 1.0
import xstudio.qml.clipboard 1.0

import "."

XsMenuItemNew {

	is_in_bar: true
	id: snapshotMenu

	property var menuContextData: undefined
	property var menu_item_enabled: true
	property var menu_icon: undefined
	property var name: "Snapshots"
	property var hotkey_sequence: undefined
	property var action_idx

	Clipboard {
		id: clipboard
	}

	property var snapshotSavePath

	function __saveSelected(buttonResult) {
		if (buttonResult == "Cancel") {
            dialogHelpers.messageDialogFunc("Snapshot Save Cancelled", "Snapshot save has been cancelled. Consider trying again!", "OK")
			return
		}
		file_functions.saveSelectionAs(snapshotSavePath)      
	}

	function __save(buttonResult) {
		if (buttonResult == "Cancel") {
            dialogHelpers.messageDialogFunc("Snapshot Save Cancelled", "Snapshot save has been cancelled. Consider trying again!", "OK")
			return
		}
		file_functions.saveSessionAs(snapshotSavePath)      
	}

    function saveSnapshotAs(savePath, selectionOnly, chaser) {
		
		snapshotSavePath = savePath
        if (savePath != sessionPath) {

            // saving a snapshot to a new path. Check if the file exists. If
			// it does warn the user they could overwrite someone else's work
            if (helpers.fileExists(savePath)) {
                dialogHelpers.multiChoiceDialog(
                    selectionOnly ? __saveSelected : __save,
                    "Warning! Snapshot overwrite requested.",
                    "The snapshot file \"" + savePath + "\" already exists. Are you sure you want to overwrite this file, as you may erase someone else's work?",
                    ["Cancel", "Overwrite"]
                )
            } else {
                if (selectionOnly) {
                    file_functions.saveSelectionAs(savePath, undefined, chaser)                    
                } else {
                    file_functions.saveSessionAs(savePath, undefined, chaser)                    
                }
            }
        } else {
            if (file_functions.sessionMTime.getTime() != helpers.getFileMTime(savePath).getTime()) {

                dialogHelpers.errorDialogFunc(
                    "Unable to Save Snapshot!",
                    "This snapshot file \"" + savePath + "\" has been modified by something or someone else! Saving now would erase their work. Try again with a new snapshot name.")

            } else {
                if (selectionOnly) {
                    file_functions.saveSelectionAs(savePath, undefined, chaser)                    
                } else {
                    file_functions.saveSessionAs(savePath, undefined, chaser)                    
                }
			}
        }
    }

	function saveSnapshot(snapshot_name, button) {

		if (button != "Save Snapshot") return
		let path = snapshotModel.buildSavePath(action_idx, snapshot_name)
		saveSnapshotAs(path, false, doRescan)

	}

	function saveSelectedSnapshot(snapshot_name, button) {

		if (button != "Save Snapshot") return
		let path = snapshotModel.buildSavePath(action_idx, snapshot_name)
		saveSnapshotAs(path, true, doRescan)
	}

	function doRescan() {
		if (action_idx && action_idx.valid) snapshotModel.rescan(action_idx, 1);
	}

	function newFolder(folder_name, button) {
		if (button != "Create Folder") return
		snapshotModel.createFolder(action_idx, folder_name)
		doRescan()
	}

	XsPreference {
        id: __snapshot_paths
        index: globalStoreModel.searchRecursive("/core/snapshot/paths", "pathRole")
    }
	property alias snapshot_paths: __snapshot_paths.value

    SessionSnapshotsMenuModel {
    	id: snapshotModel
    	paths: snapshot_paths
		onJsonChanged: {
			menu_model_index = snapshotModel.index(-1, -1)
		}

		// we provide this function which is called by certain instances of
		// XsMenuItem within the sub menus that we are dynamically building
		// to show the filesystem tree in these menus.
		// When a sub menu becomes visible, we get the XsSnapshotMenuModel to
		// rescan the filesystem folder whose content is shown in the given
		// sub-menu.
		function menuItemVisibilityChanged(index, visibility, panel) {
			if (visibility) {
				rescan(index, 1);
			}
		}

		function nodeActivated(index, data, panel) {

			var action_type = get(index, "user_data")
			var path = get(index, "snapshot_filesystem_path")
			var name = get(index, "name")
			action_idx = index.parent

			if (action_type == "SNAPSHOT_REMOVE_SNAPSHOT") {

				let v = snapshot_paths
				let new_v = []
				for(let i =0; i< v.length;i++) {
					if(helpers.QUrlFromQString(path) != helpers.QUrlFromQString(v[i].path))
						new_v.push(v[i])
				}
				snapshot_paths = new_v

			} else if (action_type == "SNAPSHOT_ADD") {

				loader.sourceComponent = new_snapshot_folder_dlg
				loader.item.visible = true

			} else if (action_type == "SNAPSHOT_SAVE") {
				saveSnapshotAs(path, false)
			} else if (action_type == "SNAPSHOT_COPY_PATH") {
				clipboard.text = helpers.pathFromURL(path)
			} else if (action_type == "SNAPSHOT_SAVE_SELECTED") {
				saveSnapshotAs(path, true)
			} else if (action_type == "SNAPSHOT_SAVEAS") {
				dialogHelpers.textInputDialog(
					saveSnapshot,
					"Save Snapshot",
					"Enter a name for your session snapshot.",
					"",
					["Cancel", "Save Snapshot"])

			} else if (action_type == "SNAPSHOT_SELECTED_SAVE") {

				dialogHelpers.textInputDialog(
					saveSelectedSnapshot,
					"Save Selected Snapshot",
					"Enter a name for your session snapshot.",
					"",
					["Cancel", "Save Snapshot"])

			} else if (action_type == "SNAPSHOT_NEW_FOLDER") {

				action_idx = index
				dialogHelpers.textInputDialog(
					newFolder,
					"Create a New Folder",
					"Enter a name for a new snapshot sub-folder",
					"",
					["Cancel", "Create Folder"])

			} else if (action_type == "SNAPSHOT_REVEAL") {
				console.log(helpers.showURIS([helpers.QUrlFromQString(path)]))
			} else if (action_type == "SNAPSHOT_IMPORT") {

				Future.promise(theSessionData.importFuture(path, null)).then(
					function(result) {
						// if (result) {
						// 	dialogHelpers.errorDialogFunc("Snapshot Loaded", "Snapshot " + name + " was added to your session.")
						// } else {
						// 	dialogHelpers.errorDialogFunc("Snapshot Error", "Snapshot " + name + " was not added to your session, an error occurred. Check your terminal for more info.")
						// }
					})

			} else if (action_type == "SNAPSHOT_LOAD") {
				file_functions.loadSessionFile(path, file_functions.getFileNameUsingLastIndexOf(path))

		   //      Future.promise(studio.loadSessionFuture(path)).then(function(result) {
					// 	// 	dialogHelpers.errorDialogFunc("Snapshot Loaded", "Snapshot " + name + " was added to your session.")
					// 	// } else {
					// 	// 	dialogHelpers.errorDialogFunc("Snapshot Error", "Snapshot " + name + " was not added to your session, an error occurred. Check your terminal for more info.")
					// 	// }
					// })
			}
		}
    }

	menu_model: snapshotModel
    menu_model_index: snapshotModel.index(-1, -1)

	Component {
		id: new_snapshot_folder_dlg
		NewSnapshotDialog {
			id: snapshot_path_dialog
			onVisibilityChanged: {
				if (!visible) {
					// not sure if this actually helps, but assuming
					// that 'unloading' the dialog destroys it
					loader.sourceComponent = undefined
				}
			}
		}
	}

	Loader {
		id: loader
	}
}

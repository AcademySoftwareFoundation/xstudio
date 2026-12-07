function getProjectIdFromList(indexlist) {
	let result = 0
	if(indexlist.length) {
		let m = indexlist[0].model
		result = m.get(indexlist[0], "projectIdRole")
	}
	return result
}

function getIds(indexlist) {
	let result = []
	if(indexlist.length) {
		let m = indexlist[0].model

		for(let i=0; i<indexlist.length; i++) {
			result.push(m.get(indexlist[i], "idRole"))
		}
	}

	return result
}

function revealMediaInShotgrid(indexes=[]) {
	if(indexes.length) {
		for(let i = 0; i< indexes.length; i++) {
			let mindex = indexes[i]
	        Future.promise(
	            mindex.model.getJSONFuture(mindex, "/metadata/shotgun/version/id")
	        ).then(function(json_string) {
	            json_string = json_string.replace(/^"|"$/g, '')
		        Future.promise(
			            helpers.openURLFuture("http://shotgun/detail/Version/"+json_string)
			        ).then(function(result) {
		        })
	        })
		}
	}
}

function createReferencePlaylists(project_id) {
	// get list of reference stems.
	let context = createContext()

	Future.promise(
	    ShotBrowserEngine.getReferenceStemsFuture(project_id)
	).then(function(sequences) {
		if(sequences.length) {
			context["theSessionData"].createDivider("Reference Playlists")
			for(let i=0; i<sequences.length; i++) {
				context["theSessionData"].createPlaylist(sequences[i]["name"])
			}
		} else {
    		context["theSessionData"].warnNotification(context["theSessionData"].index(0,0), "No Reference Sequences Found")
		}
	});
}


function resolvePlaylistLink(indexes=[]) {
	// get metadata from playlists..
	let resolved = []

	for(let i = 0; i< indexes.length; i++) {
		let meta = theSessionData.getJSON(theSessionData.getPlaylistIndex(indexes[i]), "/metadata/shotgun/playlist/id")
		if(meta)
			resolved.push("http://shotgun/detail/Playlist/"+meta)
	}

	return resolved
}

function revealPlaylistInShotgrid(indexes=[]) {
	let links = resolvePlaylistLink(indexes)
	for(let i = 0; i< links.length; i++) {
		if(links[i])
	        Future.promise(
	            helpers.openURLFuture(links[i])
	        ).then(function(result) {
	        })
	}
}


function getLink(indexes=[]) {
	let result = []
	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)

		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			let t = m.get(indexes[i], "typeRole")

			if(["Version", "Note", "Playlist"].includes(t)) {
				let id = m.get(indexes[i], "idRole")
				result.push("http://shotgun/detail/"+t+"/"+id)
			}
		}
	}

	return result;
}

function revealInShotgrid(indexes=[]) {
	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)

		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			let t = m.get(indexes[i], "typeRole")

			if(["Version", "Note", "Playlist"].includes(t)) {
				let id = m.get(indexes[i], "idRole")
		        Future.promise(
		            helpers.openURLFuture("http://shotgun/detail/"+t+"/"+id)
		        ).then(function(result) {
		        })
			}
		}
	}
}

function loadAnnotations(indexes=[]) {

	let context = createContext()
    let images = []


	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)

		let m = indexes[0].model

		for(let i = 0; i< indexes.length; i++) {
			let anno =  m.get(indexes[i], "attachmentsRole")
			let project =  m.get(indexes[i], "projectRole")

            anno.forEach(function (item, index) {
	            images.push(encodeURI(ShotBrowserEngine.downloadImage(
    	            item.id,
        	        "Attachment",
            	    item.name,
	            	project)))
            	})
        }
	}

	if(images.length) {
        if(!context["sessionSelectionModel"].currentIndex.valid) {
            var index = context["theSessionData"].createPlaylist("Add Media")
            Future.promise(index.model.handleDropFuture(Qt.CopyAction, {"text/uri-list": images}, index)).then(function(quuids){
               context["mediaSelectionModel"].selectFirstNewMedia(index, quuids)
            })
        }
        else {
            let index = context["sessionSelectionModel"].currentIndex
			if(context["mediaSelectionModel"].selectedIndexes.length && nextItem(context["mediaSelectionModel"].selectedIndexes[0]).valid)
				index = nextItem(context["mediaSelectionModel"].selectedIndexes[0])

            Future.promise(index.model.handleDropFuture(Qt.CopyAction, {"text/uri-list": images}, index)).then(function(quuids){
                context["mediaSelectionModel"].selectFirstNewMedia(index, quuids)
            })
        }
	}
}


function getAllIndexes(model) {
	// need to map from display model to selection model..
	// selection model is always the result model... (I hope)
	let indexes = []

	for(let r =0; r < model.count; r++) {
		indexes.push(model.modelIndex(r))
	}
	return indexes
}

function revealMediaInIvyStalker(indexes=[]) {
	if(indexes.length) {
		for(let i = 0; i< indexes.length; i++) {
			let mindex = indexes[i]
	        Future.promise(
	            mindex.model.getJSONObjectFuture(mindex, "/metadata/shotgun/version")
	        ).then(function(json_obj) {
	        	let sid = json_obj.id
	        	let job = json_obj.relationships.project.data.name
	            helpers.startDetachedProcess(
	            	"dnenv-do",
	            	[job, "--", "dnrun", "--show", job, "shotgun.launch_stalker", JSON.stringify({"entity_type":"Version", "selected_ids": String(sid)})]
	            )
	        })
		}
	}
}

function revealMediaInIvy(indexes=[]) {
	if(indexes.length) {
		for(let i = 0; i< indexes.length; i++) {
			let mindex = indexes[i]
	        Future.promise(
	            mindex.model.getJSONObjectFuture(mindex, "/metadata/shotgun/version")
	        ).then(function(json_obj) {
	        	let uuid = json_obj.attributes.sg_ivy_dnuuid
	        	let job = json_obj.relationships.project.data.name
	            helpers.startDetachedProcess("dnenv-do", [job, "--", "ivybrowser", "--no-prefs", uuid])
	        })
		}
	}
}

function revealInApp(indexes=[]) {
	indexes = mapIndexesToResultModel(indexes)

	if(indexes.length) {
		let m = indexes[0].model

		for(let i = 0; i< indexes.length; i++) {
			let p = m.get(indexes[i], "frameSequenceRole")

			Future.promise(
	            helpers.openURLFuture("file://"+p)
	        ).then(function(result) {})
		}
	}
}

function revealInIvy(indexes=[]) {
	indexes = mapIndexesToResultModel(indexes)
	let project = helpers.getEnv("SHOW")
	let uuids = []

	if(indexes.length) {
		let m = indexes[0].model

		for(let i = 0; i< indexes.length; i++) {
			let t = m.get(indexes[i], "typeRole")

			if(["Version"].includes(t)) {
				uuids.push(helpers.QUuidToQString(m.get(indexes[i], "stalkUuidRole")))
				project = m.get(indexes[i], "projectRole")
			}
		}
		if(uuids.length)
            helpers.startDetachedProcess("dnenv-do", [project, "--", "ivybrowser", "--no-prefs"].concat(uuids))
	}
}

function revealInIvyStalker(indexes=[]) {
	indexes = mapIndexesToResultModel(indexes)
	let project = helpers.getEnv("SHOW")
	let ids = []

	if(indexes.length) {
		let m = indexes[0].model

		for(let i = 0; i< indexes.length; i++) {
			let t = m.get(indexes[i], "typeRole")

			if(["Version"].includes(t)) {
				ids.push(m.get(indexes[i], "idRole"))
				project = m.get(indexes[i], "projectRole")
			}
		}
		if(ids.length)
            helpers.startDetachedProcess(
            	"dnenv-do",
            	[project, "--", "dnrun", "--show", project, "shotgun.launch_stalker", JSON.stringify({"entity_type":"Version", "selected_ids": ids.join(",")})]
            )
	}
}


function getJSON(indexes=[]) {
	let jsn = []
	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)

		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			jsn.push(m.get(indexes[i], "jsonRole"))
		}
	}
	return jsn
}

function getDNUuid(indexes=[]) {
	let jsn = []
	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)

		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			jsn.push(helpers.QUuidToQString(m.get(indexes[i], "stalkUuidRole") ))
		}
	}
	return jsn
}

function orderByRole(indexes, role) {
	let unordered = mapIndexesToResultModel(indexes)
	if(unordered.length) {
		let m = unordered[0].model;
		unordered.sort((a,b) =>  {
			let aa = m.get(a, role)
			let bb = m.get(b, role)
		  if (aa > bb) {
		    return 1;
		  }
		  if (aa < bb) {
		    return -1;
		  }
		  return 0;
		})
	}

	return unordered
}

function orderByNoteShot(indexes) {
	let unordered = mapIndexesToResultModel(indexes)
	if(unordered.length) {
		let m = unordered[0].model;
		unordered.sort((a,b) =>  {
			let aa = m.get(a, "versionNameRole")
			let bb = m.get(b, "versionNameRole")

			aa = aa ? aa.replace(/^[^_]+_/, "") : ""
			bb = bb ? bb.replace(/^[^_]+_/, "") : ""

			if (aa > bb) {
				return 1;
			}
			if (aa < bb) {
				return -1;
			}
			return 0;
		})
	}

	return unordered
}

function getNote(indexes=[]) {
	let txt = ""
	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)
		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			txt += m.get(indexes[i], "subjectRole") + "\n"
			txt += m.get(indexes[i], "contentRole") + "\n\n"
		}
	}
	return txt
}

function getNoteHTML(indexes=[]) {
	let txt = ""
	if(indexes.length) {
		indexes = mapIndexesToResultModel(indexes)
		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			let t = m.get(indexes[i], "typeRole")
			let id = m.get(indexes[i], "idRole")
			let url = "http://shotgun/detail/" + t + "/" + id

			txt += "<P>";
			txt += "<A href=\"" + url + "\"><B>" + m.get(indexes[i], "subjectRole") + "</B></A><BR>";
			txt += "<pre>"+m.get(indexes[i], "contentRole")+"</pre>";
			txt += "</P>";
		}
	}
	return txt
}

function downloadMissingMovies(indexes=[]) {
	if(indexes.length) {
		for(let i = 0; i< indexes.length; i++) {
			let m = indexes[i].model

            if(m.get(indexes[i], "mediaStatusRole") != "Online")
                downloadMovies([indexes[i]])
        }
    }
}

function refreshMetadata(indexes=[]) {
	if(indexes.length) {
		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
		    Future.promise(ShotBrowserEngine.refreshMetadataFuture(m.get(indexes[i], "actorUuidRole"))).then(
		        function(result) {},
		        function() {}
		    )
		}
	}
}

function useCache(indexes=[], sourceName=null) {
	for(let i = 0; i < indexes.length; i++) {
        let actoruuid = theSessionData.get(indexes[i], "imageActorUuidRole")
        let image_source = theSessionData.searchRecursive(actoruuid, "actorUuidRole", indexes[i])

        if(sourceName) {
        	let found = theSessionData.getIndexesByName(indexes[i], sourceName, "MediaSource");
        	if(found.length)
        		image_source = found[0]
        	else {
	    		theSessionData.warnNotification(indexes[i], "Quick Cache Failed, MediaSource doesn't exist!")
        		continue;
        	}
        }

        if (image_source.valid) {
        	let uuid = theSessionData.processingNotification(indexes[i], "Quick Caching - " + (sourceName ? sourceName : "Current"))
		    Future.promise(ShotBrowserEngine.remapCachePathFuture(image_source)).then(
		        function(result) {
		    		theSessionData.infoNotification(indexes[i], "Quick Caching - " + (sourceName ? sourceName : "Current"), 10, uuid)
		        },
		        function(error) {
		    		theSessionData.warnNotification(indexes[i], "Quick Cache Failed, Media not found!", 20, uuid)
		        }
		    )
		}
	}
}

function downloadMovies(indexes=[]) {
	if(indexes.length) {
		let m = indexes[0].model
		for(let i = 0; i< indexes.length; i++) {
			// console.log(m.get(indexes[i], "actorUuidRole"))

		    Future.promise(ShotBrowserEngine.addDownloadToMediaFuture(m.get(indexes[i], "actorUuidRole"))).then(
		        function(result) {
		            let jsn = JSON.parse(result)
		            if(jsn.actor_uuid)
		                m.set(indexes[i], jsn.actor_uuid, "imageActorUuidRole")
		        },
		        function() {
		        }
		    )
		}
	}
}

function mapIndexToSourceModel(index) {
	let result = index

	if(index.model instanceof QTreeModelToTableModel) {
		result = mapIndexToSourceModel(index.model.mapToModel(index))
	} else if(index.model instanceof ShotBrowserSequenceFilterModel) {
		result = mapIndexToSourceModel(index.model.mapToSource(index))
	}

	return result
}
function mapIndexToResultModel(index) {
	let result = index

	if(index.model instanceof QTreeModelToTableModel) {
		result = mapIndexToResultModel(index.model.mapToModel(index))
	} else if(index.model instanceof ShotBrowserResultFilterModel) {
		result = mapIndexToResultModel(index.model.mapToSource(index))
	}

	return result
}


function mapIndexesToResultModel(indexes) {
	let result = indexes

	if(indexes.length) {
		let m = indexes[0].model
		if(m instanceof QTreeModelToTableModel) {
			// map to source model
			let tmp_indexes = []
			for(let i = 0; i<indexes.length; i++) {
				tmp_indexes.push(m.mapToModel(indexes[i]))
			}
			result = mapIndexesToResultModel(tmp_indexes)
		} else if(m instanceof ShotBrowserResultFilterModel) {
			let tmp_indexes = []
			for(let i = 0; i<indexes.length; i++) {
				tmp_indexes.push(m.mapToSource(indexes[i]))
			}
			result = mapIndexesToResultModel(tmp_indexes)
		}
	}

	return result
}

function nextItem(index) {
	return index.model.index(index.row + 1, 0, index.parent)
}

function compareMediaCallback(context, playlist_uuid, uuids) {
	// find selected media.

    if(uuids.length) {
        let plindex =  context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
	 	let tmp = []

	 	for(let i=0;i<context["mediaSelectionModel"].selectedIndexes.length;i++)
		 	tmp.push(context["mediaSelectionModel"].model.get(context["mediaSelectionModel"].selectedIndexes[i], "actorUuidRole"))

		let first_new_index = context["mediaSelectionModel"].selectedIndexes.length

	 	for(let i=0;i<uuids.length;i++)
		 	tmp.push(helpers.QVariantFromUuidString(uuids[i]))

    	context["mediaSelectionModel"].selectNewMedia(plindex, tmp, first_new_index)

    	// find index of first new item.
		// let first_new = plindex.model.searchRecursive(helpers.QVariantFromUuidString(uuids[0]), "actorUuidRole")
		// mediaSelectionModel.select(first_new, ItemSelectionModel.setCurrentIndex)

		// the 'playheadKeySubplayheadIndex' is the index in the selection for
		// the current playhead that is put on screen (except for String compare mode)
		// Playhead has N subPlayheads

		// playheadKeySubplayheadIndex = first_new_index

    }
}

function conformToNewSequenceCallback(context, playlist_uuid, uuids) {
   if(uuids.length) {
        let plindex = context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
		// console.log(plindex)
		let indexes = []
		for(let i=0;i<uuids.length;i++) {
			indexes.push(context["theSessionData"].searchRecursive(uuids[i],"actorUuidRole", plindex))
		}
		context["appWindow"].conformTool().conformToNewSequence(indexes, plindex)
	}
}


// add results and compare them
// add next to media selection ?
function compareSelectedResults(indexes=[]) {
	// insert after first media selection..
	if(viewedMediaSetProperties.values.typeRole == "Timeline") {
		// add media to playlist
		// add media on to new track based off sparse track ?
		// but only if metadata matches ..
		addToSequence(indexes)

	} else {
		if(mediaSelectionModel.selectedIndexes.length && indexes.length) {
	        let media_uuid = null
	        let next = nextItem(mediaSelectionModel.selectedIndexes[mediaSelectionModel.selectedIndexes.length-1])
	        if(next.valid) {
				media_uuid = mediaSelectionModel.model.get(next, "actorUuidRole")
	        }

			addToCurrentMediaContainer(indexes, {"before_uuid": media_uuid, "callback": compareMediaCallback})
		}
	}
}


function getNextMediaUuid() {
    let media_uuid = null
    let indexes = mediaSelectionModel.selectedIndexes

	if(indexes.length) {
        let next = nextItem(indexes[indexes.length-1])
        if(next.valid) {
			media_uuid = mediaSelectionModel.model.get(next, "actorUuidRole")
        }
	}
	return media_uuid
}

function replaceMediaCallback(context, playlist_uuid, uuids) {
	// find selected media.
    if(uuids.length && context["mediaSelectionModel"].selectedIndexes.length) {
        let mi = context["mediaSelectionModel"].selectedIndexes[0]

        // select playlist.
        let plindex =  context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
		context["sessionSelectionModel"].setCurrentIndex(
			plindex,
			ItemSelectionModel.ClearAndSelect)

		context["mediaSelectionModel"].selectNewMedia(plindex, uuids, -1, ItemSelectionModel.Select)
    	context["mediaSelectionModel"].model.removeRows(mi.row, 1, mi.parent)
    }
}

function replaceSelectedResults(indexes=[]) {
	if(viewedMediaSetProperties.values.typeRole == "Timeline") {
		// add media to playlist
		// replace media into clip current in view port.
		// but only if metadata matches ..
		replaceToSequence(indexes)
	} else {
		if(mediaSelectionModel.selectedIndexes.length && indexes.length) {
		    let media_uuid = null
		    let next = nextItem(mediaSelectionModel.selectedIndexes[0])
		    if(next.valid) {
				media_uuid = mediaSelectionModel.model.get(next, "actorUuidRole")
		    }
			addToCurrentMediaContainer([indexes[0]], {"before_uuid": media_uuid, "callback": replaceMediaCallback})
		}
	}
}

function selectFirstMediaCallback(context, playlist_uuid, uuids) {
    if(uuids.length) {
        let plindex =  context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
		context["sessionSelectionModel"].setCurrentIndex(
			plindex,
			ItemSelectionModel.ClearAndSelect)
    	context["mediaSelectionModel"].selectFirstNewMedia(plindex, uuids)
    }
}

function _conformMediaCallback(context, playlist_uuid, uuids, conformTrackIndex) {
	let sindex = context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
	if(uuids.length && sindex.model.get(sindex, "typeRole") == "Timeline") {
		// get indexes from media uuids.
		let tmp = []
		// console.log(uuids,sindex, sindex.model.rowCount(sindex), sindex.model.get(sindex.model.index(0,0,sindex), "typeRole"))
        for(let i=0;i<uuids.length;i++) {
        	let mi = sindex.model.search(uuids[i], "actorUuidRole", sindex.model.index(0,0,sindex))
        	if(mi.valid)
	            tmp.push(mi)
	        else {
	        	// retry after delay and UI hasn't updated yet...
	        	delayCallback(1000, function() {_conformMediaCallback(context, playlist_uuid, uuids, conformTrackIndex)})
	        	return
	        }
        }

        if(tmp.length)
			context["appWindow"].conformTool().conformToSequence(tmp, sindex, "Added Media", conformTrackIndex)
    	else
	        console.log("appWindow.conformTool().conformToSequence", tmp, sindex, "Added Media", conformTrackIndex)
	}
}


function conformMediaCallback(context, playlist_uuid, uuids) {
	let sindex = context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
    let clipIndex = context["theSessionData"].getTimelineClipIndex(sindex, currentPlayhead.logicalFrame)
    _conformMediaCallback(context, playlist_uuid, uuids, context["theSessionData"].getTimelineTrackIndex(clipIndex))
}

function conformMediaToConformTrackCallback(context, playlist_uuid, uuids) {
	let sindex = context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
    let clipIndex = context["theSessionData"].getTimelineClipIndex(sindex, currentPlayhead.logicalFrame)
    _conformMediaCallback(context, playlist_uuid, uuids, context["theSessionData"].index(-1,-1))
}

function replaceConformMediaCallback(context, playlist_uuid, uuids) {
	let sindex = context["theSessionData"].searchRecursive(playlist_uuid,"actorUuidRole")
	if(uuids.length && sindex.model.get(sindex, "typeRole") == "Timeline") {
		// get indexes from media uuids.
		let tmp = []
		// console.log(uuids,sindex, sindex.model.rowCount(sindex), sindex.model.get(sindex.model.index(0,0,sindex), "typeRole"))
        for(let i=0;i<uuids.length;i++) {
        	let mi = sindex.model.search(uuids[i], "actorUuidRole", sindex.model.index(0,0,sindex))
        	if(mi.valid)
	            tmp.push(mi)
	        else {
	        	// retry after delay and UI hasn't updated yet...
	        	delayCallback(1000, function() {replaceConformMediaCallback(context, playlist_uuid, uuids)})
	        	return
	        }
	    }

        // we use the current active clip to select the conform track.
        let clipIndex = context["theSessionData"].getTimelineClipIndex(sindex, currentPlayhead.logicalFrame)
        // assumes clips are not nested..
		context["appWindow"].createConformTool()
		context["appWindow"].conformTool().replaceToSequence(tmp, sindex, context["theSessionData"].getTimelineTrackIndex(clipIndex))
	}
}

function _Timer() {
	return Qt.createQmlObject("import QtQuick; Timer {}", appWindow);
}

function delayCallback(delayTime, cb) {
     let timer = new _Timer();
     timer.interval = delayTime;
     timer.repeat = false;
     timer.triggered.connect(cb);
     timer.start();
}

function selectTimelineNoSelectCallback(context, playlist_index, uuids) {
	delayCallback(1000, function() {
     	selectTimelineCallback(context, playlist_index, uuids, 4, false)
	});
}

function selectTimelineCallback(context, playlist_index, uuids, wait=4, select=true) {
	playlist_index = context["theSessionData"].getPlaylistIndex(playlist_index)
    if(uuids.length) {
		// make the playlist expand itself in the playlist panels
		// theSessionData.set(playlist_index, true, "expandedRole")
    	let tindex = context["theSessionData"].searchRecursive(helpers.QVariantFromUuidString(uuids[0]), "actorUuidRole", playlist_index)
    	if(tindex.valid) {

			context["appWindow"].createConformTool()

			// prepare timeline...
			context["appWindow"].conformTool().conformPrepareSequence(tindex, false)

			// this puts the timeline into timeline panels
			// give timeline time to prepare or it gets upset.
			if(select) {
				delayCallback(1000, function() {
					context["sessionSelectionModel"].setCurrentIndex(
						helpers.makePersistent(tindex),
						ItemSelectionModel.ClearAndSelect)
					// viewedMediaSetIndex = helpers.makePersistent(tindex)
				});
			}
		} else if(wait) {
			delayCallback(1000, function() {
		     	selectTimelineCallback(context, playlist_index, uuids, wait-1, select)
			});
		} else {
			console.log("Failed to get timeline index", uuids, playlist_index)
		}
    }
}

function addToSequence(indexes=[],  options= {"viewed": true} ) {
	let viewed = options.viewed ?? true;
	let current_pl = viewed ? viewedMediaSetProperties.values.actorUuidRole : inspectedMediaSetProperties.values.actorUuidRole

	options["playlist_uuid"] = current_pl

	if(viewed)
		options["callback"] = conformMediaCallback
	else
		options["callback"] = conformMediaToConformTrackCallback

	addToPlaylist(indexes, options)
}

function replaceToSequence(indexes=[], callback=replaceConformMediaCallback) {
	let current_pl = viewedMediaSetProperties.values.actorUuidRole

	addToPlaylist(indexes, {"playlist_uuid": current_pl, "callback":callback})
}

function addToCurrentMediaContainer(indexes=[], options= {"before_uuid": null, "callback": selectFirstMediaCallback, "viewed":true}) {
	let viewed = options.viewed ?? true;
	let callback = options.callback ?? selectFirstMediaCallback;

	let current_pl = viewed ? viewedMediaSetProperties.values.actorUuidRole : inspectedMediaSetProperties.values.actorUuidRole

	options["playlist_uuid"] = current_pl
	options["callback"] = callback

	addToPlaylist(indexes, options)
}

function addToNewPlaylist(indexes=[], options= {"before_uuid": null, "callback": null}) {
	// we can probably be smarter..
	// as we can at least determine the preset used ?
	let playlistname = "Playlist {}"
	if(indexes.length) {
		let ind = mapIndexesToResultModel(indexes)
		let cc = ind[0].model.customContext
		if(cc != undefined && cc.project_name != undefined && cc.preset_name != undefined) {
			playlistname = cc.project_name + " - " + cc.preset_name
		}
	}
	options["playlist_name"] = theSessionData.getNextName(playlistname)

	addToPlaylist(indexes, options)
}


function loadShotGridPlaylist(shotgrid_playlist_id, name=null, query_context={}) {

	// capture inherited context so it doesn't go out of scope if the delgate is destroyed..
	let context = createContext()

	// console.log("createPlaylist", name)
	let plindex = context["theSessionData"].createPlaylist(name, true, false)

	let notify_uuid = context["theSessionData"].processingNotification(plindex, "Loading ShotGrid Playlist")

	// mark playlist as busy.
    // plindex.model.set(plindex, true, "busyRole")

	// get playlist actor uuid
	let pl_actor_uuid = plindex.model.get(plindex, "actorUuidRole")

    // if(make_active){
    //     app_window.sessionFunction.setActivePlaylist(index)
    // }

	// get versions..

    Future.promise(ShotBrowserEngine.getPlaylistVersionsFuture(shotgrid_playlist_id)).then(function(json_string) {
        try {
            var data = JSON.parse(json_string)
            if(data["data"]){
        		// take name from playlist..
            	if(name == null) {
            		context["theSessionData"].set(plindex, data['data']['attributes']['code'], "nameRole")
            	}

            	// inject shotgrid json into playlist
                Future.promise(plindex.model.setJSONFuture(plindex, JSON.stringify(data['data']), "/metadata/shotgun/playlist")).then(
                    function(result) {
                    },
                    function() {
                    }
                )
                Future.promise(plindex.model.setJSONFuture(plindex, JSON.stringify({"icon": "qrc:/shotbrowser_icons/shot_grid.svg", "tooltip": "ShotGrid Playlist"}), "/ui/decorators/shotgrid")).then(
                    function(result) {
                    },
                    function() {
                    }
                )

                data["context"] = query_context

                // add versions to playlist.
                Future.promise(ShotBrowserEngine.addVersionToPlaylistFuture(JSON.stringify(data), pl_actor_uuid)).then(
                    function(json_string) {
                    	// var uuids = JSON.parse(json_string)
                    	// if(uuids.length) {
                     //    	let tmp = []//uuids.length
                     //    	for(let i=0;i<1;i++)
	                    //     	tmp.push(helpers.QVariantFromUuidString(uuids[i]))

	                    //     mediaSelectionModel.selectNewMedia(plindex, tmp)
                     //    }

                        // plindex.model.set(plindex, false, "busyRole")

						// selects the playlist so it is what's showing in
						// the viewport
						// sessionSelectionModel.setCurrentIndex(plindex, ItemSelectionModel.ClearAndSelect)
						context["theSessionData"].infoNotification(plindex, "Loaded ShotGrid Playlist", 5, notify_uuid)
                        // ShotgunHelpers.handle_response(json_string)
                    },
                    function() {
						context["theSessionData"].warnNotification(plindex, "Failed Loading ShotGrid Playlist", 10, notify_uuid)
                    }
                )
            } else {
				context["theSessionData"].warnNotification(plindex, "Failed Loading ShotGrid Playlist", 10, notify_uuid)
            }
	        } catch(err) {
				context["theSessionData"].warnNotification(plindex, "Failed Loading ShotGrid Playlist", 10, notify_uuid)

			    // plindex.model.set(plindex, false, "busyRole")
    			// console.log("loadShotgridPlaylist", err, json_string)
		    	// dialogHelpers.errorDialogFunc("Load Shotgrid Playlist", err + "\n" + json_string)
		}
	})
}

function loadShotgridPlaylists(indexes=[]) {
	indexes = mapIndexesToResultModel(indexes)

	if(indexes.length) {
		// console.log("loadShotgridPlaylists", indexes.length)
		let m = indexes[0].model
		for(let i=0; i<indexes.length; i++) {
			// console.log("loadShotgridPlaylists", m.get(indexes[i], "typeRole"))
			if(m.get(indexes[i], "typeRole") == "Playlist") {
				// create playlist
				let name = m.get(indexes[i], "nameRole")
		        let shotgrid_playlist_id = m.get(indexes[i], "idRole")
				loadShotGridPlaylist(shotgrid_playlist_id, name, m.context)
			}
		}
	}
}

function addToCurrent(indexes=[], options={"viewed":true, "addMode":"After"}) {
	let viewed = options.viewed ?? true;
	let addMode = options.addMode ?? "After";

	if(viewedMediaSetProperties.values.typeRole == "Timeline") {
		addToSequence(indexes, options)
	} else {
		// shouldn't this be before media uuid ?

		let afterMediaUuid = null
		if(addMode == "After") {
			afterMediaUuid = getNextMediaUuid()
		} else if(addMode == "Front") {
			// need first entry in list..
			let media_list = theSessionData.index(0, 0, viewed ? viewedMediaSetProperties.index : inspectedMediaSetProperties.index)
			if(theSessionData.rowCount(media_list)){
				afterMediaUuid = theSessionData.get(theSessionData.index(0,0,media_list), "actorUuidRole")
			}
		} else if(addMode == "End") {
			//  null uuid == end.
		}

		options["before_uuid"] =  afterMediaUuid;
		options["viewed"] = viewed;

		addToCurrentMediaContainer(indexes, options);
	}
}

function addSequencesToNewPlaylist(indexes=[], callback=selectTimelineCallback) {
	indexes = mapIndexesToResultModel(indexes)

	for(let i=0; i<indexes.length;i++) {
		let sequenceRole = indexes[i].model.get(indexes[i],"sequenceRole")

		if(i != indexes.length-1)
			addSequencesToPlaylist([indexes[i]], null, sequenceRole ? sequenceRole : "ShotBrowser Sequence", selectTimelineNoSelectCallback)
		else
			addSequencesToPlaylist([indexes[i]], null, sequenceRole ? sequenceRole : "ShotBrowser Sequence", callback)
	}
}

function addSequencesToCurrentMediaContainer(indexes=[], viewed=true, callback=selectTimelineCallback) {
	let current_pl = viewed ? viewedMediaSetProperties.index : inspectedMediaSetProperties.index

	addSequencesToPlaylist(indexes, current_pl, "ShotBrowser Sequence", callback)
}

function createContext() {
	return {
		"theSessionData": theSessionData,
		"mediaSelectionModel": mediaSelectionModel,
		"sessionSelectionModel": sessionSelectionModel,
		"appWindow": appWindow
	}
}

function addSequencesToPlaylist(indexes, playlist_index=null, playlist_name ="ShotBrowser Sequence", callback=selectTimelineCallback) {
	let context = createContext()

	indexes = mapIndexesToResultModel(indexes)

	if(indexes.length) {
		let m = indexes[0].model

		// need more control to inject metadata into timeline
		// we need to grab stalks from ivy, based off preferred sequence.

		for(let i =0; i <indexes.length; i++) {
			let path = ShotBrowserEngine.getSequencePath(
				m.sequenceSource,
				m.get(indexes[i], "projectRole"),
				m.get(indexes[i], "stalkUuidRole")
			)

			if(path != "") {
				let meta = m.get(indexes[i], "jsonRole");
				if(!playlist_index || !playlist_index.valid)
					playlist_index = context["theSessionData"].createPlaylist(playlist_name)

				// wait...
				delayCallback(1000, function() {
			        Future.promise(context["theSessionData"].importTimelineFuture(playlist_index, path)).then(
			            function(tindex){
			            	// inject shotgrid metadata ?
			            	// all a bit hacky ..
			            	context["theSessionData"].setJSONObject(tindex, meta, "/metadata/shotgun/version")

							let sequenceName = context["theSessionData"].get(tindex, "nameRole")
							// regex will idenfiy an otio file with a creation date encoded in it's name
							const regex = /.+(\d{4}-?\d{2}-?\d{2})/
							if (!regex.test(sequenceName) && ("attributes" in meta) && ("code" in meta["attributes"])) {
								// Some OTIO publishes have long and descriptive names, often with a date encoded in
								// the name, but other OTIO publishes are less usefully named like 'source.otio'. For
								// the latter case we use the stemname for the Seuqence that's being created.
								context["theSessionData"].set(tindex,  meta["attributes"]["code"], "nameRole")
							}

			            	callback(context, playlist_index, [context["theSessionData"].get(tindex, "actorUuidRole")])
			            },
				        function(err) {
					    	dialogHelpers.errorDialogFunc("Add Sequence", err)
				        }
			        )
			    })
			} else {
		    	dialogHelpers.errorDialogFunc("Add Sequence", "Timeline not found " + path)
			}
		}
	}
}

function addToPlaylist(indexes=[], options = {"playlist_uuid": null, "before_uuid":null, "playlist_name":null, "callback":null, "with_notes": false}) {

	let playlist_uuid = options.playlist_uuid ?? null;
	let before_uuid = options.before_uuid ?? null;
	let playlist_name = options.playlist_name ??  theSessionData.getNextName("Playlist {}");
	let callback = options.callback ??  null;
	let with_notes = options.with_notes ??  false;

	let context = createContext()

	indexes = mapIndexesToResultModel(indexes)

	let shotgrid_playlists = []

	if(indexes.length) {
		if(before_uuid == null)
			before_uuid = helpers.QVariantFromUuidString("")

		let m = indexes[0].model

		let data = new Map()
		data["context"] = m.context
		data["data"] = []

		// our indexes might not be versions...
		//  we need to somehow get a version from the thing..

		for(let i=0; i<indexes.length; i++) {
			if(m.get(indexes[i], "typeRole") == "Version") {
				data["data"].push(m.get(indexes[i], "jsonRole"))
			} else if(m.get(indexes[i], "typeRole") == "Note") {
				let project_id = m.get(indexes[i],"projectIdRole")
				let version_ids = m.get(indexes[i], "linkedVersionsRole")
				let attachment = m.get(indexes[i], "annotationRole")

				if(version_ids.length && project_id) {
					let tmp = JSON.parse(ShotBrowserEngine.getVersions(project_id, version_ids))
					for(let j=0; j<tmp["data"].length; j++) {
						if(with_notes && attachment != undefined)
							tmp["data"][j]["attachment"] = attachment;
						data["data"].push(tmp["data"][j])
					}
		        }
			} else if(m.get(indexes[i], "typeRole") == "Playlist") {
				shotgrid_playlists.push(indexes[i])
			}
		}

		if(data["data"].length) {
			// we call this for playlists.. and need special handling..
			if(playlist_uuid == null) {
				let plindex = context["theSessionData"].createPlaylist(playlist_name)
		  	    playlist_uuid =  helpers.QVariantFromUuidString(plindex.model.get(plindex, "actorUuidRole"))
			}

	 	    Future.promise(ShotBrowserEngine.addVersionsToPlaylistFuture(data, playlist_uuid, before_uuid)).then(
		        function(json_string) {
	                try {
	                    var data = JSON.parse(json_string)
	                    if(callback)
		                    callback(context, playlist_uuid, data)

	                    // app_window.sessionFunction.setActivePlaylist(index)
	                    // app_window.requestActivate()
	                    // app_window.raise()
	                    // sessionWidget.playerWidget.forceActiveFocus()

	                    // // add media uuid to selection and focus it.
	                    // let mind = sessionSelectionModel.model.search("{"+data[0]+"}", "actorUuidRole", sessionSelectionModel.model.index(0,0, index))
	                    // if(mind.valid)
	                    //     app_window.sessionFunction.setActiveMedia(mind)

	                } catch(err) {
	                    console.log(err)
				    	dialogHelpers.errorDialogFunc("Add To Playlist", err + "\n" + json_string)
	                }
		        },
		        function() {
		        }
		    )
	 	}

	 	if(shotgrid_playlists.length)
	 		loadShotgridPlaylists(shotgrid_playlists)
	}
}


function selectItem(selectionModel, index) {
	selectionModel.select(index, ItemSelectionModel.ClearAndSelect)
}

function ctrlSelectItem(selectionModel, index) {
	//  make sure we don't have mixed selections / cross group selections.
	if(selectionModel.selectedIndexes.length && selectionModel.selectedIndexes[0].parent != index.parent)
		selectItem(selectionModel, index)
	else
		selectionModel.select(index, ItemSelectionModel.Toggle)
}

function altSelectItem(selectionModel, index, onlyShots=false) {
	// expand and select children..
	selectionModel.model.expandRecursively(index.row, -1)
	// select all leafs.
	let depth = selectionModel.model.depthAtRow(index.row)
	let selection = []
	for(let i = index.row+1; selectionModel.model.depthAtRow(i) > depth ;i++) {
		if(onlyShots) {
			let clickIndex = mapIndexToSourceModel(selectionModel.model.index(i, 0, index.parent))
			if(clickIndex.model.get(clickIndex,"typeRole") == "Shot")
				selection.push(selectionModel.model.index(i, 0, index.parent))
		}
		else
			selection.push(selectionModel.model.index(i, 0, index.parent))
	}

	if(onlyShots) {
		let clickIndex = mapIndexToSourceModel(index)
		if(clickIndex.model.get(clickIndex,"typeRole") == "Shot")
			selectionModel.select(index, ItemSelectionModel.Toggle)
		else
			selectionModel.select(index, ItemSelectionModel.Deselect)
	} else {
		selectionModel.select(index, ItemSelectionModel.Toggle)
	}
	selectionModel.select(helpers.createItemSelection(selection), ItemSelectionModel.Toggle)
}

function shiftSelectItem(selectionModel, index) {
	let sel = selectionModel.selectedIndexes
	if(sel.length) {
		if(selectionModel.selectedIndexes[0].parent != index.parent)
			selectItem(selectionModel, index)
		else {

			// find last selected entry ?
			let m = sel[sel.length-1]
			let s = Math.min(index.row, m.row)
			let e = Math.max(index.row, m.row)
			let items = []

			for(let i=s; i<=e; i++) {
				items.push(selectionModel.model.index(i, 0, index.parent))
			}
			selectionModel.select(helpers.createItemSelection(items), ItemSelectionModel.ClearAndSelect)
		}
	} else {
		selectItem(selectionModel, index)
	}
}

function updateMetadata(enabled, mediaUuid, clipUuid) {

	if(enabled && ShotBrowserEngine.liveLinkKey != mediaUuid + clipUuid) {
        ShotBrowserEngine.liveLinkKey = mediaUuid + clipUuid
		let mindex = null
		let cindex = null

        if(mediaUuid != "{00000000-0000-0000-0000-000000000000}")
			mindex = theSessionData.searchRecursive(mediaUuid, "actorUuidRole", theSessionData.index(0, 0))

        if(clipUuid != "{00000000-0000-0000-0000-000000000000}")
			cindex = theSessionData.searchRecursive(clipUuid, "idRole", theSessionData.index(0, 0))

        if(mindex && mindex.valid) {
            Future.promise(
                mindex.model.getJSONFuture(mindex, "", true)
            ).then(function(json_string) {
                // ShotBrowserEngine.liveLinkKey = mediaUuid
                // inject current sources.
                let jsn = JSON.parse(json_string)
                try {
	                let image_actor_idx = mindex.model.searchRecursive(mindex.model.get(mindex, "imageActorUuidRole"), "actorUuidRole", mindex)
	                let audio_actor_idx = mindex.model.searchRecursive(mindex.model.get(mindex, "audioActorUuidRole"), "actorUuidRole", mindex)

	                if(image_actor_idx.valid) {
	                	jsn["metadata"]["image_source"] = [image_actor_idx.model.get(image_actor_idx,"nameRole")]
	                } else {
		                jsn["metadata"]["image_source"] = ["movie_dneg"]
	                }
	                if(audio_actor_idx.valid) {
	                	jsn["metadata"]["audio_source"] = [audio_actor_idx.model.get(audio_actor_idx,"nameRole")]
	                } else {
		                jsn["metadata"]["audio_source"] = ["movie_dneg"]
	                }
	            }catch(err){}

	            if(cindex && cindex.valid)
	            	jsn["metadata"]["clip"] = cindex.model.get(cindex,"propertyRole")

                ShotBrowserEngine.liveLinkMetadata = JSON.stringify(jsn)
            })
            return true
        } else {
			ShotBrowserEngine.liveLinkMetadata = ""
        }
    }
    return false;
}

function transfer(destination, indexes, leafs=[]) {
    let project = null
    let deps = "0"

	indexes = mapIndexesToResultModel(indexes)

	console.log(indexes, leafs)

    if(indexes.length) {
    	let model = indexes[0].model
    	let sources = new Map()

	    for(let i=0; i < indexes.length; i++) {
	    	try {
	    		let uuids = []

		        if(project == null)
		            project = model.get(indexes[i],"projectRole")

 		    	let location = model.get(indexes[i],"locationRole")
		        let dnuuid = model.get(indexes[i],"stalkUuidRole")

		        let ttype = model.get(indexes[i],"twigTypeRole")
		        if(ttype == "package/asset")
		    		deps = "1";

		        if(leafs.length) {
		        	// need to get ivy entry for this uuid..
		        	let versions = ShotBrowserEngine.getIvyVersion(project, dnuuid);
		    		versions.files.forEach(function (item, index) {
		    			if(leafs.includes(item.name)) {
		    				uuids.push(helpers.QVariantFromUuidString(item.id))
		    			}
		    		});
		        } else {
		        	uuids.push(dnuuid);
		        }

 		    	if(location && uuids.length) {
			    	if(!sources.has(location))
			    		sources.set(location, [])

			    	for(let j = 0; j < uuids.length; j++) {
				        sources.get(location).push(uuids[j])
			    	}
			    } else {
			    	console.log("No source location found for", dnuuid, location, uuids)
			    }
   	    	} catch (err) {
	    		console.log(err)
	    	}
	    }

	    if(project == null)
	    	project = helpers.getEnv("SHOW")

	    if(project && destination && sources.size) {
			sources.forEach((value, key) => {
			    var fa = ShotBrowserEngine.requestFileTransferFuture(value, project, key, destination, deps)

			    Future.promise(fa).then(
			        function(result) {}
			    )
			});
	    }
	}
}

function transferMedia(destination, indexes, leafs=[]) {
    let project = null
    let deps = "0"

    if(indexes.length) {
    	let model = indexes[0].model
    	let sources = new Map()

	    for(let i=0; i < indexes.length; i++) {
	    	try {
	    		let uuids = []

		        if(project == null)
		            project = JSON.parse(theSessionData.getJSON(indexes[i], "/metadata/shotgun/version/relationships/project/data/name"))
		    	let source = JSON.parse(theSessionData.getJSON(indexes[i], "/metadata/shotgun/version/attributes/sg_location"))
		    	let type = JSON.parse(theSessionData.getJSON(indexes[i], "/metadata/shotgun/version/attributes/sg_twig_type_code"))
		    	if(type == "apkg")
		    		deps = "1";

		    	if(leafs.length) {
		    		// search through ivy metadata for leaf dnuuids
		    		let versions = JSON.parse(theSessionData.getJSON(indexes[i], "/metadata/ivy/version/files"))
		    		versions.forEach(function (item, index) {
		    			if(leafs.includes(item.name)) {
		    				uuids.push(item.id)
		    			}
		    		});
		    	} else {
		    		uuids.push(JSON.parse(theSessionData.getJSON(indexes[i], "/metadata/shotgun/version/attributes/sg_ivy_dnuuid")))
		    	}

		    	if(source && uuids.length) {
			    	if(!sources.has(source))
			    		sources.set(source, []);

			    	for(let j = 0; j < uuids.length; j++)
				        sources.get(source).push(helpers.QVariantFromUuidString(uuids[j]))
				} else {
					console.log("No uuids or source");
				}
	    	} catch (err) {
	    		console.log(err)
	    		// failed try uri
	    		// they need to use the transfertool

	    		// path based seems to require filenames in a txt file, not are arguments.

                // let ms = theSessionData.searchRecursive(theSessionData.get(indexes[i], "imageActorUuidRole"), "actorUuidRole", indexes[i])

                // if(ms.valid) {
                //     let v = theSessionData.get(ms, "pathRole")
                //     if(v != undefined)
                //         path_items.push(v)
                // }
	    	}
	    }

	    if(project == null)
	    	project = helpers.getEnv("SHOW")

	    if(project && destination && sources.size) {
			sources.forEach(function (value, key, map) {
			    var fa = ShotBrowserEngine.requestFileTransferFuture(value, project, key, destination, deps)

			    Future.promise(fa).then(
			        function(result) {}
			    )
			});
	    }
	}
}

function syncPlaylistFromShotGrid(playlistUuid, matchOrder=false, callback=null) {
    Future.promise(
        ShotBrowserEngine.refreshPlaylistVersionsFuture(playlistUuid, matchOrder)
    ).then(
	    function(json_string) {
	    	if(callback) {
		    	callback(json_string)
		    }
		},
	    function() {
	    	// dialogHelpers.errorDialogFunc("SG Playlist Reloaded", "Failed")
	    }
    )
}


function syncPlaylistToShotGrid(playlistUuid, append=false, callback=null) {
    Future.promise(
        ShotBrowserEngine.updatePlaylistVersionsFuture(playlistUuid, append)
    ).then(function(json_string) {
    	if(callback)
	    	callback(json_string)
    })
}

function publishPlaylistToShotGrid(playlistUuid, projectId, name, location, playlistType, callback=null ) {
    Future.promise(
        ShotBrowserEngine.createPlaylistFuture(playlistUuid, projectId, name, location, playlistType)
    ).then(
	    function(json_string) {
	    	if(callback)
		    	callback(json_string)
	    },
	    function() {
	    }
    )
}

function getValidMediaCount(playlistUuid, callback=console.log) {
    Future.promise(
        ShotBrowserEngine.getPlaylistLinkMediaFuture(playlistUuid)
    ).then(function(json_string) {
        Future.promise(
            ShotBrowserEngine.getPlaylistValidMediaCountFuture(playlistUuid)
        ).then(function(json_string) {
        	callback(json_string)
        })
    })
}

function refreshTags(selected) {
        // build list of REF tag entries and pass to sequence tree..
    let tags = []
    let indexs =  mapIndexesToResultModel(selected)
    indexs.forEach(function (item, index) {
        item.model.get(item, "tagRole").forEach(function (tag, tindex) {
            if(tag.name.startsWith("REF-"))
                tags.push(tag)
        })
    })
    assetBaseModel.tags = tags
    sequenceBaseModel.tags = tags
}

function tagResultVersions(type, id, results, prerun=true) {
	let reftag = ShotBrowserEngine.refTagNameFromEntity(type, id)
	let indexes = mapIndexesToResultModel(results)

	if(prerun) {
		Future.promise(
		        ShotBrowserEngine.tagEntityFromNameFuture(
		        	indexes[0].model.get(indexes[0], "typeRole"),
		        	indexes[0].model.get(indexes[0], "idRole"),
		        	reftag
		        )
		    ).then(
			    function(json_string) {
			    	try {
			    		let obj = JSON.parse(json_string)
			    		indexes[0].model.set(indexes[0], obj.data.relationships.tags.data, "tagRole")
		                refreshTags(results)

			    	} catch(err) {
			    		console.log(err, json_string)
			    	}
					tagResultVersions(type, id, results, false)
			    },
			    function(err) {
			    	console.log("ERROR: tagResultVersions", type, id, indexes[0], err)
			    	tagResultVersions(type, id, results, false)
			    }
		    )
	} else {
		indexes.splice(0, 1)
		indexes.forEach(function (item, index) {
			Future.promise(
			        ShotBrowserEngine.tagEntityFromNameFuture(
			        	item.model.get(item, "typeRole"),
			        	item.model.get(item, "idRole"),
			        	reftag
			        )
			    ).then(
				    function(json_string) {
				    	try {
				    		let obj = JSON.parse(json_string)
				    		item.model.set(item, obj.data.relationships.tags.data, "tagRole")
			                refreshTags(results)
				    	} catch(err) {
				    		console.log(err)
				    	}
				    },
				    function(err) {
				    	console.log("ERROR: tagResultVersions", type, id, item, err)
				    }
			    )
		})
	}
}

function untagResultVersions(tagid, results) {
	let indexes = mapIndexesToResultModel(results)

	indexes.forEach(function (item, index) {
		// console.log("unlink", item.model.get(item, "typeRole"), item.model.get(item, "idRole"), tagid)
		Future.promise(
		        ShotBrowserEngine.untagEntityFuture(
		        	item.model.get(item, "typeRole"),
		        	item.model.get(item, "idRole"),
		        	tagid
		        )
		    ).then(
			    function(json_string) {
			    	try {
			    		let obj = JSON.parse(json_string);
			    		item.model.set(item, obj.data.relationships.tags.data, "tagRole");
		                refreshTags(results);
			    	} catch(err) {
			    		console.log(err)
			    	}
			    },
			    function(err) {
			    	console.log("ERROR: untagResultVersions", type, id, item, err)
			    }
		    )
	})
}


function updateSnapshotFolders(project) {
	let local_path = "file:///jobs/"+project+"/REF/xstudio/snapshots";
	let sync_path = "file:///jobs/SITE/xstudiofs/" + project;
	let has_local = helpers.urlExists(local_path);
	let has_sync = helpers.urlExists(sync_path);
	let create_local = has_local;
	let create_sync = has_sync;

	if(project) {
		snapshot_paths.forEach(function (item, index) {
			if(item.path == local_path)
				create_local = false;
			if(item.path == sync_path)
				create_sync = false;
		})

		snapshot_paths.forEach(function (item, index) {
			if(item.path == sync_path && !has_local && item.name.endsWith(" SYNC")) {
				let tmp = JSON.parse(JSON.stringify(snapshot_paths))
				tmp[index].name = project
				snapshot_paths = tmp
			}
		})

		if(create_local) {
            let v = JSON.parse(JSON.stringify(snapshot_paths))
            v.push({'path': local_path, "name": project})
            snapshot_paths = v
		}

		if(create_sync) {
            let v = JSON.parse(JSON.stringify(snapshot_paths))
            v.push({'path': sync_path, "name": has_local ? project + " SYNC" : project})
            snapshot_paths = v
		}
	}
}



function markAsHero(mediaSelection, state) {
	//get version metadata..

	mediaSelection.forEach(function (item, index) {
	        Future.promise(
	            item.model.getJSONFuture(item, "/metadata/shotgun/version/id")
	        ).then(function(json_string) {
	            json_string = json_string.replace(/^"|"$/g, '')

		        Future.promise(
		            ShotBrowserEngine.updateEntityFuture("Version", parseInt(json_string), JSON.stringify({"sg_is_hero": state}), ["id","sg_is_hero"])
			    ).then(function(result) {
			    	// console.log(result)
			    })
	        })
	})
}


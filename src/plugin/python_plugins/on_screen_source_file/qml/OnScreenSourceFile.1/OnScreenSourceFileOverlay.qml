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

// This overlay is as simple as it gets. We're just putting a circle in a corner
// of the screen that shows the 'flag' colour that is set on the media item that
// is on screen. If no flag is set, we don't show anything
Item {

    id: root
    width: Math.max(text_metrics.width, text_metrics2.width) + padding*2
    height: text_metrics.height + text_metrics2.height + padding*(2 + show_audio_source)
    property var padding: font_size*scalingFactor*0.25

    visible: video_file != undefined && opacity != 0.0

    property var video_file: {
        if (show_video_source && typeof(viewportPlayhead.playheadImageURI) == "string") {
            let v = helpers.fileFromURL(viewportPlayhead.playheadImageURI)
            if (v == "") {
                return "Video: none"
            } else {
                return "Video: " + v
            }
        }
        return ""
    }
    property var audio_uri: viewportPlayhead.playheadAudioURI
    property var video_uri: viewportPlayhead.playheadImageURI

    property string audio_file: {
        if (show_audio_source && typeof(viewportPlayhead.playheadAudioURI) == "string") {
            let a = helpers.fileFromURL(viewportPlayhead.playheadAudioURI)
            if (a == "") {
                return "Audio: none"
            } else {
                return "Audio: " + a
            }
        }
        return ""
    }

    property var alltext: video_file + audio_file
    onAlltextChanged: {
        root.opacity = 1.0
        if (auto_hide && text != "") {
            auto_hide_timer.running = false
            auto_hide_timer.running = true
        }
    }

    Rectangle {
        anchors.fill: parent
        color: "black"
        opacity: 0.5
    }

    ColumnLayout {

        id: column
        anchors.fill: parent
        anchors.margins: padding
        spacing: padding

        XsText {

            id: thetext
            Layout.alignment: horizAlign
            Layout.preferredHeight: text == "" ? 0 : text_metrics.height
            Layout.preferredWidth: text_metrics.width
            font.pixelSize: Math.round(font_size*scalingFactor)
            text: video_file
            color: font_colour
        }

        XsText {

            id: audioText        
            Layout.alignment: horizAlign
            Layout.preferredHeight: text == "" ? 0 : text_metrics2.height
            Layout.preferredWidth: text_metrics2.width
            font.pixelSize: Math.round(font_size*scalingFactor)
            text: audio_file
            color: font_colour

        }
    }
        
    XsTimer {
        id: auto_hide_timer
        interval: hide_timeout*1000
        running: false
        repeat: false
        onTriggered: root.opacity = 0
    }

    TextMetrics {
        id:     text_metrics
        font:   thetext.font
        text:   thetext.text
    }

    TextMetrics {
        id:     text_metrics2
        font:   audioText.font
        text:   audioText.text
    }

    // access the 'dnmask_settings' attribute group
    XsModuleData {
        id: onscreen_attrs
        modelDataName: "on_screen_source_file"
    }


    XsAttributeValue {
        id: __font_colour
        attributeTitle: "Font Colour"
        model: onscreen_attrs
    }
    property alias font_colour: __font_colour.value

    XsAttributeValue {
        id: __hide_timeout
        attributeTitle: "Auto Hide Timeout (seconds)"
        model: onscreen_attrs
    }
    property alias hide_timeout: __hide_timeout.value

    XsAttributeValue {
        id: __auto_hide
        attributeTitle: "Auto Hide"
        model: onscreen_attrs
    }
    property alias auto_hide: __auto_hide.value

    XsAttributeValue {
        id: __the_text
        attributeTitle: "Display Text"
        model: onscreen_attrs
    }
    property alias display_text: __the_text.value

    XsAttributeValue {
        id: __font_size
        attributeTitle: "Font Size"
        model: onscreen_attrs
    }
    property alias font_size: __font_size.value

    XsAttributeValue {
        id: __show_video_source
        attributeTitle: "Show Video Source"
        model: onscreen_attrs
    }
    property alias show_video_source: __show_video_source.value

    XsAttributeValue {
        id: __show_audio_source
        attributeTitle: "Show Audio Source"
        model: onscreen_attrs
    }
    property alias show_audio_source: __show_audio_source.value


}
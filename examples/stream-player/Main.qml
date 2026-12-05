import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import StreamPlayer

// The player's window: a panel per open session, with its video, what its pipelines
// measure, and controls for the backchannel and for inserting stages.
ApplicationWindow {
    id: window

    required property Supervisor supervisor

    width: 1000
    height: 680
    visible: true
    title: qsTr("Stream Player")

    header: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8

            Button {
                objectName: "openButton"
                text: qsTr("Open session")
                onClicked: window.supervisor.openSession()
            }
            Label { text: qsTr("Loss %") }
            SpinBox {
                // In tenths of a percent.
                objectName: "lossBox"
                from: 0
                to: 500
                value: Math.round(window.supervisor.lossPercent * 10)
                textFromValue: (v) => (v / 10).toFixed(1)
                valueFromText: (text) => Math.round(Number(text) * 10)
                onValueModified: window.supervisor.lossPercent = value / 10
            }
            Label { text: qsTr("Jitter ms") }
            SpinBox {
                objectName: "jitterBox"
                from: 0
                to: 500
                value: window.supervisor.jitterMs
                onValueModified: window.supervisor.jitterMs = value
            }
            Item { Layout.fillWidth: true }
            Label {
                objectName: "threadsLabel"
                text: qsTr("%1 threads").arg(window.supervisor.threadsRunning)
            }
        }
    }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth

        Flow {
            width: parent.width
            padding: 8
            spacing: 8

            Repeater {
                model: window.supervisor.sessions

                delegate: Frame {
                    id: panel

                    required property var modelData
                    readonly property SessionHandle session: modelData

                    objectName: "panel" + session.session
                    width: 480

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 4

                        RowLayout {
                            Label {
                                text: qsTr("Session %1").arg(panel.session.session)
                                font.bold: true
                                Layout.fillWidth: true
                            }
                            Button {
                                objectName: "keyFrameButton" + panel.session.session
                                text: qsTr("Key frame")
                                onClicked: panel.session.requestKeyFrame()
                            }
                            Button {
                                objectName: "closeButton" + panel.session.session
                                text: qsTr("Close")
                                onClicked: window.supervisor.closeSession(panel.session.session)
                            }
                        }

                        FrameView {
                            objectName: "video" + panel.session.session
                            renderer: panel.session.renderer
                            Layout.fillWidth: true
                            Layout.preferredHeight: width * 9 / 16

                            MouseArea {
                                anchors.fill: parent
                                onClicked: (mouse) => panel.session.sendInput(mouse.x, mouse.y)
                            }
                        }

                        GridLayout {
                            columns: 4
                            columnSpacing: 12
                            Layout.fillWidth: true

                            Label { text: qsTr("Frames") }
                            Label { objectName: "frames" + panel.session.session; text: panel.session.framesShown }
                            Label { text: qsTr("Audio") }
                            Label { text: qsTr("%1 s").arg((panel.session.audioPlayedMs / 1000).toFixed(1)) }
                            Label { text: qsTr("Video late") }
                            Label { text: qsTr("%1 ms").arg(panel.session.videoLateMs.toFixed(1)) }
                            Label { text: qsTr("Audio late") }
                            Label { text: qsTr("%1 ms").arg(panel.session.audioLateMs.toFixed(1)) }
                            Label { text: qsTr("A/V offset") }
                            Label {
                                objectName: "avOffset" + panel.session.session
                                text: qsTr("%1 ms").arg(panel.session.avOffsetMs.toFixed(1))
                            }
                            Label { text: qsTr("Underruns") }
                            Label { text: panel.session.underruns }
                            Label { text: qsTr("Packets lost") }
                            Label { text: qsTr("%1 of %2").arg(panel.session.packetsLost).arg(panel.session.packetsSent) }
                            Label { text: qsTr("Key frames asked") }
                            Label { text: panel.session.keyFrameRequests }
                        }

                        ProgressBar {
                            objectName: "level" + panel.session.session
                            from: 0
                            to: 0.5
                            value: panel.session.audioLevel
                            Layout.fillWidth: true
                        }

                        Label {
                            text: panel.session.audioPipeline
                            wrapMode: Text.Wrap
                            font.family: "monospace"
                            Layout.fillWidth: true
                        }
                        Label {
                            text: panel.session.videoPipeline
                            wrapMode: Text.Wrap
                            font.family: "monospace"
                            Layout.fillWidth: true
                        }

                        RowLayout {
                            ComboBox {
                                id: line
                                objectName: "insertLine" + panel.session.session
                                model: ["audio", "video"]
                            }
                            SpinBox {
                                id: position
                                objectName: "insertPosition" + panel.session.session
                                from: 0
                                to: 9
                                value: 2
                            }
                            TextField {
                                id: stage
                                objectName: "insertStage" + panel.session.session
                                placeholderText: qsTr("gain -6")
                                Layout.fillWidth: true
                            }
                            Button {
                                objectName: "insertButton" + panel.session.session
                                text: qsTr("Insert")
                                onClicked: insertError.text = panel.session.insertStage(line.currentText, position.value, stage.text)
                            }
                        }
                        Label {
                            id: insertError
                            objectName: "insertError" + panel.session.session
                            color: "firebrick"
                            wrapMode: Text.Wrap
                            visible: text.length > 0
                            Layout.fillWidth: true
                        }
                    }
                }
            }
        }
    }

    footer: Label {
        objectName: "lastError"
        text: window.supervisor.lastError
        padding: 4
        visible: text.length > 0
    }
}

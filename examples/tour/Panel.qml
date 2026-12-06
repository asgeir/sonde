// The tour's Qt Quick panel (design 0064), inside the Qt Widgets window: a slider, and a
// dial bound to it until "Reset dial" assigns the dial a value, which breaks the binding.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: panel
    objectName: "levelPanel"
    color: palette.window
    implicitWidth: 260
    implicitHeight: 150

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8

        Label {
            objectName: "levelLabel"
            text: "Level: " + Math.round(slider.value)
        }
        Slider {
            id: slider
            objectName: "levelSlider"
            from: 0
            to: 100
            value: 40
            Layout.fillWidth: true
        }
        RowLayout {
            Dial {
                id: dial
                objectName: "levelDial"
                from: 0
                to: 100
                value: slider.value // follows the slider, until something assigns it
                implicitWidth: 64
                implicitHeight: 64
            }
            Button {
                objectName: "resetDialButton"
                text: "Reset dial"
                onClicked: dial.value = 0 // an assignment: the binding to the slider is gone
            }
        }
    }
}

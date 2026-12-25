import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Effects

Item {
    id: root
    width: 1920
    height: 1080

    readonly property bool isPrimary: (typeof primaryScreen === "undefined") ? true : primaryScreen
    readonly property bool isDark: String(config.darkMode).toLowerCase() === "true"
    readonly property color accent: config.accentColor ? config.accentColor : "#2080eb"
    readonly property string localeCode: config.locale ? String(config.locale) : "pt_BR"
    readonly property bool isPt: localeCode.indexOf("pt") === 0
    readonly property string bgFile: config.background ? String(config.background) : "wallpaper.jpg"

    property int userIndex: (userModel && userModel.lastIndex >= 0) ? userModel.lastIndex : 0
    property int sessionIndex: (sessionModel && sessionModel.lastIndex >= 0) ? sessionModel.lastIndex : 0
    property string errorText: ""
    property bool loggingIn: false
    property bool capsOn: false

    function currentUserName() {
        if (!userModel || userModel.count === 0) return "user"
        var idx = userModel.index(userIndex, 0)
        return userModel.data(idx, Qt.UserRole + 1) || "user"
    }

    function currentUserRealName() {
        if (config.displayName && String(config.displayName).length > 0 && (!userModel || userModel.count <= 1)) {
            return String(config.displayName)
        }
        if (!userModel || userModel.count === 0) return "User"
        var idx = userModel.index(userIndex, 0)
        var real = userModel.data(idx, Qt.UserRole + 2)
        return (real && String(real).length > 0) ? String(real) : currentUserName()
    }

    function currentUserIcon() {
        if (config.avatar && String(config.avatar).length > 0 && (!userModel || userModel.count <= 1)) {
            return String(config.avatar)
        }
        if (!userModel || userModel.count === 0) return ""
        var idx = userModel.index(userIndex, 0)
        var ico = userModel.data(idx, Qt.UserRole + 4)
        return ico ? String(ico) : ""
    }

    function currentSessionName() {
        if (!sessionModel || sessionModel.count === 0) return "Wayfire"
        var idx = sessionModel.index(sessionIndex, 0)
        return sessionModel.data(idx, Qt.UserRole + 4) || "Wayfire"
    }

    function cycleSession() {
        if (!sessionModel || sessionModel.count <= 1) return
        sessionIndex = (sessionIndex + 1) % sessionModel.count
    }

    function cycleUser(delta) {
        if (!userModel || userModel.count <= 1) return
        userIndex = (userIndex + delta + userModel.count) % userModel.count
        errorText = ""
        pwField.text = ""
        pwField.forceActiveFocus()
    }

    function doLogin() {
        if (loggingIn) return
        if (pwField.text.length === 0) {
            errorText = isPt ? "Digite sua senha" : "Enter your password"
            shakeAnim.restart()
            return
        }
        errorText = ""
        loggingIn = true
        sddm.login(currentUserName(), pwField.text, sessionIndex)
    }

    function formatClock() {
        var d = new Date()
        var daysPt = ["dom", "seg", "ter", "qua", "qui", "sex", "sáb"]
        var monthsPt = ["jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"]
        var daysEn = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"]
        var monthsEn = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]
        var hh = ("0" + d.getHours()).slice(-2)
        var mm = ("0" + d.getMinutes()).slice(-2)
        if (isPt) {
            return daysPt[d.getDay()] + ", " + d.getDate() + " " + monthsPt[d.getMonth()] + "   " + hh + ":" + mm
        }
        return daysEn[d.getDay()] + ", " + monthsEn[d.getMonth()] + " " + d.getDate() + "   " + hh + ":" + mm
    }

    property string clockText: formatClock()

    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: {
            root.clockText = root.formatClock()
            if (typeof keyboard !== "undefined" && keyboard !== null) {
                root.capsOn = keyboard.capsLock
            }
        }
    }

    Connections {
        target: sddm
        function onLoginFailed() {
            root.loggingIn = false
            root.errorText = root.isPt ? "Senha incorreta. Tente novamente." : "Incorrect password. Try again."
            pwField.text = ""
            pwField.forceActiveFocus()
            shakeAnim.restart()
        }
        function onLoginSucceeded() {
            root.loggingIn = false
            root.errorText = ""
        }
    }

    Component.onCompleted: {
        if (typeof keyboard !== "undefined" && keyboard !== null) {
            capsOn = keyboard.capsLock
        }
        if (isPrimary) {
            pwField.forceActiveFocus()
        }
    }

    // ---- Wallpaper Background with Smooth Frosted Blur ----
    Rectangle {
        anchors.fill: parent
        color: isDark ? "#121212" : "#1b263b"
    }

    Image {
        id: bgImage
        anchors.fill: parent
        source: bgFile
        fillMode: Image.PreserveAspectCrop
        smooth: true
        asynchronous: false
        visible: false
    }

    MultiEffect {
        source: bgImage
        anchors.fill: bgImage
        blurEnabled: true
        blur: 0.62
        blurMax: 44
        brightness: isDark ? -0.18 : -0.05
        saturation: 0.14
    }

    // Soft atmospheric vignette
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: isDark ? "#55000000" : "#22000000" }
            GradientStop { position: 0.5; color: isDark ? "#35000000" : "#12000000" }
            GradientStop { position: 1.0; color: isDark ? "#66000000" : "#34000000" }
        }
    }

    // ---- Classic Snow Leopard 10.6 Top Menu Bar ----
    Rectangle {
        id: topBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 29
        gradient: Gradient {
            GradientStop { position: 0.0; color: isDark ? "#cc262626" : "#f2f6f9fe" }
            GradientStop { position: 0.5; color: isDark ? "#cc1f1f1f" : "#e8e8eef7" }
            GradientStop { position: 1.0; color: isDark ? "#cc1a1a1a" : "#e6dce4f0" }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: 1
            color: isDark ? "#33ffffff" : "#44000000"
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            spacing: 12

            Row {
                spacing: 8
                Layout.alignment: Qt.AlignVCenter
                Text {
                    text: "󰣇"
                    font.family: "JetBrainsMono Nerd Font Propo, JetBrainsMono Nerd Font, Inter, sans-serif"
                    font.pixelSize: 15
                    color: isDark ? "#f0f0f0" : "#181d26"
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: "Arch Linux"
                    font.family: "Inter, SF Pro Text, sans-serif"
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    color: isDark ? "#f0f0f0" : "#181d26"
                    anchors.verticalCenter: parent.verticalCenter
                }
            }

            Item { Layout.fillWidth: true }

            // Session Switcher Pill (primary screen)
            Rectangle {
                visible: root.isPrimary
                Layout.alignment: Qt.AlignVCenter
                height: 21
                implicitWidth: sessRow.implicitWidth + 16
                radius: 6
                color: sessMouse.containsMouse
                       ? (isDark ? "#33ffffff" : "#22000000")
                       : (isDark ? "#1affffff" : "#12000000")
                border.width: 1
                border.color: isDark ? "#28ffffff" : "#22000000"

                Row {
                    id: sessRow
                    anchors.centerIn: parent
                    spacing: 5
                    Text {
                        text: root.currentSessionName()
                        font.family: "Inter, sans-serif"
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        color: isDark ? "#ebebeb" : "#1d2430"
                    }
                    Text {
                        visible: sessionModel && sessionModel.count > 1
                        text: "▾"
                        font.pixelSize: 10
                        color: isDark ? "#b0b0b0" : "#4a5568"
                    }
                }

                MouseArea {
                    id: sessMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.cycleSession()
                }
            }

            Text {
                Layout.alignment: Qt.AlignVCenter
                text: root.clockText
                font.family: "Inter, SF Pro Text, sans-serif"
                font.pixelSize: 13
                font.weight: Font.DemiBold
                color: isDark ? "#f0f0f0" : "#181d26"
            }
        }
    }

    // ---- Secondary Monitor Subtle Clock ----
    Column {
        visible: !root.isPrimary
        anchors.centerIn: parent
        spacing: 6
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: Qt.formatTime(new Date(), "hh:mm")
            font.family: "Inter, SF Pro Display, sans-serif"
            font.pixelSize: 72
            font.weight: Font.Light
            color: "#e6ffffff"
        }
    }

    // ---- Snow Leopard 10.6 Modernized Central Frosted Glass Card ----
    Item {
        id: cardWrap
        visible: root.isPrimary
        width: 410
        height: 406
        anchors.centerIn: parent
        anchors.verticalCenterOffset: 8

        property real shakeOffset: 0
        transform: Translate { x: cardWrap.shakeOffset }

        SequentialAnimation {
            id: shakeAnim
            NumberAnimation { target: cardWrap; property: "shakeOffset"; to: -13; duration: 48; easing.type: Easing.InOutQuad }
            NumberAnimation { target: cardWrap; property: "shakeOffset"; to: 13; duration: 55; easing.type: Easing.InOutQuad }
            NumberAnimation { target: cardWrap; property: "shakeOffset"; to: -9; duration: 50; easing.type: Easing.InOutQuad }
            NumberAnimation { target: cardWrap; property: "shakeOffset"; to: 9; duration: 50; easing.type: Easing.InOutQuad }
            NumberAnimation { target: cardWrap; property: "shakeOffset"; to: -4; duration: 42; easing.type: Easing.InOutQuad }
            NumberAnimation { target: cardWrap; property: "shakeOffset"; to: 0; duration: 42; easing.type: Easing.OutQuad }
        }

        // Card drop shadow
        Rectangle {
            id: cardShadowSrc
            anchors.fill: cardRect
            radius: cardRect.radius
            color: "#000000"
            visible: false
        }
        MultiEffect {
            source: cardShadowSrc
            anchors.fill: cardRect
            shadowEnabled: true
            shadowColor: "#88000000"
            shadowBlur: 0.9
            shadowVerticalOffset: 18
            shadowHorizontalOffset: 0
        }

        Rectangle {
            id: cardRect
            anchors.fill: parent
            radius: 20
            gradient: Gradient {
                GradientStop { position: 0.0; color: isDark ? "#e62a2a2a" : "#ebf8fafe" }
                GradientStop { position: 0.55; color: isDark ? "#e6212121" : "#e3edf2fa" }
                GradientStop { position: 1.0; color: isDark ? "#eb1a1a1a" : "#e6e2eaf5" }
            }
            border.width: 1
            border.color: isDark ? "#33ffffff" : "#ccffffff"

            // Classic Snow Leopard top glass sheen highlight
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: 1
                height: 68
                radius: 19
                gradient: Gradient {
                    GradientStop { position: 0.0; color: isDark ? "#1cffffff" : "#80ffffff" }
                    GradientStop { position: 1.0; color: "#00ffffff" }
                }
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 28
                anchors.bottomMargin: 20
                anchors.leftMargin: 32
                anchors.rightMargin: 32
                spacing: 0

                // ---- Metallic Bevel Circular Avatar ----
                Item {
                    Layout.alignment: Qt.AlignHCenter
                    width: 96
                    height: 96

                    Rectangle {
                        anchors.fill: parent
                        radius: 48
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: isDark ? "#66ffffff" : "#ffffff" }
                            GradientStop { position: 1.0; color: isDark ? "#22ffffff" : "#b8c4d6" }
                        }
                        border.width: 1
                        border.color: isDark ? "#44ffffff" : "#55000000"
                    }

                    Rectangle {
                        id: avatarInner
                        anchors.fill: parent
                        anchors.margins: 4
                        radius: 44
                        clip: true
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: Qt.lighter(root.accent, 1.32) }
                            GradientStop { position: 0.52; color: root.accent }
                            GradientStop { position: 1.0; color: Qt.darker(root.accent, 1.28) }
                        }

                        // Fallback user initial
                        Text {
                            visible: avatarImg.status !== Image.Ready
                            anchors.centerIn: parent
                            text: root.currentUserRealName().charAt(0).toUpperCase()
                            font.family: "Inter, SF Pro Display, sans-serif"
                            font.pixelSize: 38
                            font.weight: Font.DemiBold
                            color: "#ffffff"
                        }

                        // Máscara circular real para recortar o avatar sem vazar nos cantos
                        Rectangle {
                            id: avatarMask
                            anchors.fill: parent
                            radius: 44
                            visible: false
                            layer.enabled: true
                        }

                        Image {
                            id: avatarImg
                            anchors.fill: parent
                            source: root.currentUserIcon()
                            fillMode: Image.PreserveAspectCrop
                            smooth: true
                            mipmap: true
                            visible: false
                        }

                        MultiEffect {
                            anchors.fill: avatarImg
                            source: avatarImg
                            maskEnabled: true
                            maskSource: avatarMask
                            maskThresholdMin: 0.5
                            maskSpreadAtMin: 0.3
                            visible: avatarImg.status === Image.Ready
                        }

                        // Subtle Aqua top gloss inside avatar
                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: parent.height * 0.45
                            radius: 44
                            gradient: Gradient {
                                GradientStop { position: 0.0; color: "#44ffffff" }
                                GradientStop { position: 1.0; color: "#00ffffff" }
                            }
                        }
                    }
                }

                // ---- User Name + Optional Switcher ----
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 14
                    spacing: 10

                    Text {
                        visible: userModel && userModel.count > 1
                        text: "‹"
                        font.pixelSize: 22
                        color: isDark ? "#a2a2a2" : "#526075"
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.cycleUser(-1)
                        }
                    }

                    Text {
                        text: root.currentUserRealName()
                        font.family: "Inter, SF Pro Display, sans-serif"
                        font.pixelSize: 21
                        font.weight: Font.Bold
                        color: isDark ? "#f2f2f2" : "#151b26"
                    }

                    Text {
                        visible: userModel && userModel.count > 1
                        text: "›"
                        font.pixelSize: 22
                        color: isDark ? "#a2a2a2" : "#526075"
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.cycleUser(1)
                        }
                    }
                }

                Text {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 3
                    text: "Arch Linux  •  " + root.currentSessionName()
                    font.family: "Inter, sans-serif"
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    color: isDark ? "#a0a0a0" : "#5c687c"
                }

                // ---- Snow Leopard Aqua Password Input + Submit Button ----
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 22
                    spacing: 9

                    Rectangle {
                        Layout.fillWidth: true
                        height: 38
                        radius: 10
                        color: isDark ? "#cc161616" : "#f5ffffff"
                        border.width: pwField.activeFocus ? 2 : 1
                        border.color: pwField.activeFocus
                                      ? root.accent
                                      : (isDark ? "#33ffffff" : "#445a6b82")

                        TextInput {
                            id: pwField
                            anchors.fill: parent
                            anchors.leftMargin: 13
                            anchors.rightMargin: 13
                            verticalAlignment: TextInput.AlignVCenter
                            echoMode: TextInput.Password
                            passwordCharacter: "●"
                            font.family: "Inter, sans-serif"
                            font.pixelSize: 14
                            color: isDark ? "#f2f2f2" : "#141923"
                            selectionColor: root.accent
                            selectedTextColor: "#ffffff"
                            clip: true
                            focus: true

                            Keys.onReturnPressed: root.doLogin()
                            Keys.onEnterPressed: root.doLogin()
                            Keys.onPressed: function(ev) {
                                if (ev.key === Qt.Key_CapsLock) {
                                    root.capsOn = !root.capsOn
                                }
                            }

                            Text {
                                anchors.fill: parent
                                verticalAlignment: Text.AlignVCenter
                                visible: pwField.text.length === 0
                                text: root.isPt ? "Digite sua senha..." : "Enter password..."
                                font.family: "Inter, sans-serif"
                                font.pixelSize: 13
                                color: isDark ? "#6e7a90" : "#8794a8"
                            }
                        }
                    }

                    // Aqua Glossy Submit Button
                    Rectangle {
                        width: 38
                        height: 38
                        radius: 19
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: submitMouse.pressed ? Qt.darker(root.accent, 1.15) : Qt.lighter(root.accent, 1.28) }
                            GradientStop { position: 0.52; color: root.accent }
                            GradientStop { position: 1.0; color: Qt.darker(root.accent, 1.22) }
                        }
                        border.width: 1
                        border.color: Qt.darker(root.accent, 1.35)
                        opacity: root.loggingIn ? 0.65 : 1.0

                        Text {
                            anchors.centerIn: parent
                            text: root.loggingIn ? "…" : "→"
                            font.family: "Inter, sans-serif"
                            font.pixelSize: 17
                            font.weight: Font.Bold
                            color: "#ffffff"
                        }

                        MouseArea {
                            id: submitMouse
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.doLogin()
                        }
                    }
                }

                // ---- Status / Error / Caps Lock Feedback ----
                Item {
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    height: 22

                    Text {
                        anchors.centerIn: parent
                        visible: root.errorText.length > 0 || root.capsOn
                        text: root.errorText.length > 0
                              ? root.errorText
                              : (root.isPt ? "⇪ Caps Lock ativado" : "⇪ Caps Lock is on")
                        font.family: "Inter, sans-serif"
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        color: root.errorText.length > 0
                               ? (isDark ? "#ff7a7a" : "#c62828")
                               : (isDark ? "#ffd166" : "#a15c00")
                    }
                }

                Item { Layout.fillHeight: true }

                // ---- Hairline Separator ----
                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: isDark ? "#22ffffff" : "#22000000"
                    Layout.bottomMargin: 14
                }

                // ---- Snow Leopard 10.6 Power Buttons Footer ----
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    component SilverPowerBtn: Rectangle {
                        property string iconText: ""
                        property string labelText: ""
                        signal clicked()

                        Layout.fillWidth: true
                        height: 34
                        radius: 9
                        gradient: Gradient {
                            GradientStop {
                                position: 0.0
                                color: btnArea.pressed
                                       ? (isDark ? "#33ffffff" : "#d0d8e4")
                                       : (btnArea.containsMouse ? (isDark ? "#38ffffff" : "#ffffff") : (isDark ? "#26ffffff" : "#f5f8fc"))
                            }
                            GradientStop {
                                position: 1.0
                                color: btnArea.pressed
                                       ? (isDark ? "#1effffff" : "#bcc6d6")
                                       : (btnArea.containsMouse ? (isDark ? "#24ffffff" : "#e4ebf5") : (isDark ? "#18ffffff" : "#d8e1ee"))
                            }
                        }
                        border.width: 1
                        border.color: isDark ? "#30ffffff" : "#444c5c75"

                        Row {
                            anchors.centerIn: parent
                            spacing: 6
                            Text {
                                text: iconText
                                font.family: "JetBrainsMono Nerd Font Propo, JetBrainsMono Nerd Font, Inter, sans-serif"
                                font.pixelSize: 13
                                color: isDark ? "#ebebeb" : "#243044"
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            Text {
                                text: labelText
                                font.family: "Inter, sans-serif"
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                color: isDark ? "#ebebeb" : "#243044"
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }

                        MouseArea {
                            id: btnArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: parent.clicked()
                        }
                    }

                    SilverPowerBtn {
                        visible: sddm.canSuspend
                        iconText: "󰤄"
                        labelText: root.isPt ? "Suspender" : "Sleep"
                        onClicked: sddm.suspend()
                    }
                    SilverPowerBtn {
                        visible: sddm.canReboot
                        iconText: "󰜉"
                        labelText: root.isPt ? "Reiniciar" : "Restart"
                        onClicked: sddm.reboot()
                    }
                    SilverPowerBtn {
                        visible: sddm.canPowerOff
                        iconText: "󰐥"
                        labelText: root.isPt ? "Desligar" : "Shut Down"
                        onClicked: sddm.powerOff()
                    }
                }
            }
        }
    }
}

#include "InputMode.h"

#include <QCoreApplication>
#include <QKeyEvent>

namespace studio {

InputMode::InputMode(QObject* parent) : QObject(parent) { QCoreApplication::instance()->installEventFilter(this); }

bool InputMode::eventFilter(QObject*, QEvent* e) {
    switch (e->type()) {
        case QEvent::KeyPress: {
            // Navigation keys switch focus rings on; typing in a field doesn't change anything.
            int k = static_cast<QKeyEvent*>(e)->key();
            if (k == Qt::Key_Tab || k == Qt::Key_Backtab || k == Qt::Key_Up || k == Qt::Key_Down || k == Qt::Key_Left ||
                k == Qt::Key_Right || k == Qt::Key_Home || k == Qt::Key_End || k == Qt::Key_PageUp || k == Qt::Key_PageDown)
                set(true);
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::TouchBegin:
            set(false);
            break;
        default:
            break;
    }
    return false;
}

void InputMode::set(bool k) {
    if (k == keyboard_) return;
    keyboard_ = k;
    emit keyboardChanged();
}

}  // namespace studio

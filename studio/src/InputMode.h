// Tracks whether the user is navigating with the keyboard, so focus rings show
// for keyboard users without flashing on every mouse click (like :focus-visible).
#pragma once

#include <QObject>

namespace studio {

class InputMode : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool keyboard READ keyboard NOTIFY keyboardChanged)

public:
    explicit InputMode(QObject* parent = nullptr);
    bool keyboard() const { return keyboard_; }

signals:
    void keyboardChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void set(bool k);
    bool keyboard_ = false;
};

}  // namespace studio

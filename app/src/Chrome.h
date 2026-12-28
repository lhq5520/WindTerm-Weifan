#pragma once

#include <QColor>
#include <QString>

class QWidget;

// The look of everything around the terminals: colours and style sheets for the bars, the side bar
// and the start page, for a light or a dark window. (The terminals themselves have no style sheet:
// that would slow their painting down.)
namespace Chrome {

struct Colors {
    QColor window;   // bars
    QColor panel;    // lists, the active tab
    QColor field;    // text fields
    QColor line;
    QColor text;
    QColor muted;
    QColor hover;
    QColor selected;
    QColor accent;
};

// Follows the palette of the application.
Colors colors();
// A style sheet that covers all the parts; set it on each of them.
QString styleSheet();
// Sets it unless it is set already (setting one is expensive and changes palettes).
void apply(QWidget* widget);

} // namespace Chrome

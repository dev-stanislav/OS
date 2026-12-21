// MiniKit: the application framework of MiniOS.
//
//     #include <minikit/minikit.h>
//
//     int main(int argc, char** argv)
//     {
//         mk::Application app("hello", argc, argv);
//         app.onLaunch = [] {
//             auto* window = mk::Window::create({.title = tr("Hello"), .size = {320, 200}});
//             auto* column = window->setContent<mk::VStack>(12, mk::Insets(24));
//             auto* label = column->add<mk::Label>(tr("Hello, world!"), mk::theme().title);
//             column->add<mk::Button>(tr("Change"), [=] { label->setText(tr("Changed")); });
//             window->show();
//         };
//         return app.run();
//     }
#pragma once

#include <minikit/window.h>

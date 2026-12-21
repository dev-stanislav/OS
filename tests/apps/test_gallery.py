"""The example application: the toolkit, the window server and the way every
other scenario finds things on the screen."""
PROGRAMS = ["gallery"]


def test_words_and_buttons(context):
    with context.server() as server:
        ui = context.start(server, "gallery")
        ui.click("Open", role="button")
        ui.wait("Open", role="text", contains=True)
        ui.click("Choices", role="item")
        assert ui.wait("Choices", role="item").selected
        context.picture(server, "gallery-choices")


def test_dark(context):
    with context.server(prefs={"appearance": {"mode": "dark"}}) as server:
        ui = context.start(server, "gallery")
        for page in ("Values", "Text", "Lists", "Table", "Tree", "Icons", "Editor", "Layout"):
            ui.click(page, role="item")
            context.picture(server, "gallery-dark-" + page.lower())
        server.verify()


def test_window_buttons(context):
    with context.server() as server:
        ui = context.start(server, "gallery")
        before = server.find(app="gallery").rect
        ui.click("Maximise", role="button")
        ui.until(lambda: server.find(app="gallery").rect[2] > before[2], "a wider window")
        ui.click("Close", role="button")
        ui.wait_window(app="gallery", gone=True)

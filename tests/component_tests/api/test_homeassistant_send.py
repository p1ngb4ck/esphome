"""Tests for the code generated for homeassistant.action, homeassistant.event and tag_scanned."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from tests.component_tests.helpers import callback_function, static_function_body

CONFIG = "tests/component_tests/api/test_homeassistant_send.yaml"


@pytest.fixture(name="main_cpp")
def fixture_main_cpp(generate_main: Callable[[str | Path], str]) -> str:
    return generate_main(CONFIG)


def _table(main_cpp: str, name: str) -> str:
    match = re.search(rf"\b{name}\[\] PROGMEM = \{{\n(.*?)\n\}};", main_cpp, re.DOTALL)
    assert match is not None, name
    return match.group(1)


def _strings(main_cpp: str) -> dict[str, str]:
    return dict(re.findall(r'static constexpr char (\w+)\[\] PROGMEM = "(.*?)";', main_cpp))


def _rows(main_cpp: str, name: str) -> list[tuple[str | None, str]]:
    """The table's rows as (key, value) strings; a lambda row is (key, "<lambda>")."""
    strings = _strings(main_cpp)
    rows: list[tuple[str | None, str]] = []
    for key, value, lambda_key in re.findall(
        r"^  (?:\{(\w+), (\w+), nullptr\}|api::HomeAssistantField<[^>]*>::from_lambda\((\w+), )",
        _table(main_cpp, name),
        re.MULTILINE,
    ):
        if lambda_key:
            rows.append((strings[lambda_key], "<lambda>"))
        else:
            rows.append((None if key == "nullptr" else strings[key], strings[value]))
    return rows


SEND = "api::send_homeassistant_fields(::api_apiserver_id, "


def _sends(text: str) -> list[tuple[str, str, str]]:
    """The sends in ``text`` as (is_event, table, "counts[, args]"), in order."""
    return re.findall(rf"{re.escape(SEND)}(true|false), ::(\w+), ([^;]*)\);", text)


def _boot_body(main_cpp: str) -> str:
    return static_function_body(
        main_cpp, callback_function(main_cpp, "startupcallback_id")
    )


def _press_body(main_cpp: str) -> str:
    match = re.search(r"add_on_press_callback\((\w+)\);", main_cpp)
    assert match is not None
    return static_function_body(main_cpp, match.group(1))


def _script_sends(main_cpp: str) -> list[tuple[str, str, str]]:
    return [send for send in _sends(main_cpp) if send[2].endswith(", level")]


def test_field_order(main_cpp: str) -> None:
    """The name comes first, then data, data_template and variables, in that order."""
    ((_, table, _),) = _sends(_boot_body(main_cpp))
    assert _rows(main_cpp, table) == [
        (None, "notify.notify"),
        ("message", "Booted"),
        ("title", "{{ name }}"),
        ("name", "<lambda>"),
    ]
    assert re.search(
        r"from_lambda\(\w+, \[\]\(\) \{\n.*return App\.get_name\(\);\n",
        _table(main_cpp, table),
        re.DOTALL,
    )


def test_action_without_response(main_cpp: str) -> None:
    """An action with no response handling is sent with the counts of each map."""
    ((is_event, _, counts),) = _sends(_boot_body(main_cpp))
    assert (is_event, counts) == ("false", "1, 1, 1")


def test_event_and_tag_scanned(main_cpp: str) -> None:
    """Events and scanned tags are sent as events."""
    (event, tag) = _sends(_press_body(main_cpp))
    assert (event[0], event[2]) == ("true", "0, 0, 0")
    assert _rows(main_cpp, event[1]) == [(None, "esphome.ring")]
    assert (tag[0], tag[2]) == ("true", "1, 0, 0")
    assert _rows(main_cpp, tag[1]) == [
        (None, "esphome.tag_scanned"),
        ("tag_id", "front_door"),
    ]


@pytest.mark.parametrize(
    ("send", "body"),
    [
        (0, "level *= 2; return level;"),
        (0, "return level *= 3;"),
        (1, "level *= 2; return level;"),
    ],
)
def test_lambdas_take_args_by_value(main_cpp: str, send: int, body: str) -> None:
    """A field lambda gets the trigger args by value, so its body may modify them."""
    table = _script_sends(main_cpp)[send][1]
    assert re.search(
        r"from_lambda\(\w+, \[\]\(int level\) \{\n.*\n  " + re.escape(body),
        _table(main_cpp, table),
    )


def test_script_actions(main_cpp: str) -> None:
    """Script actions pass the script parameters to the field lambdas."""
    (service, event) = _script_sends(main_cpp)
    assert (service[0], service[2]) == ("false", "2, 0, 0, level")
    assert _rows(main_cpp, service[1])[0] == (None, "light.turn_on")
    assert (event[0], event[2]) == ("true", "1, 0, 0, level")
    assert _rows(main_cpp, event[1])[0] == (None, "esphome.level")


def test_action_with_response_is_an_object(main_cpp: str) -> None:
    """on_error waits for the response, so the action keeps its object; on_error is a function."""
    match = re.search(
        r"new\((\w+)\) api::HomeAssistantServiceCallAction<>"
        r"\(api_apiserver_id, (\w+), 0, 0, 0\);",
        main_cpp,
    )
    assert match is not None
    action, table = match.groups()
    assert _rows(main_cpp, table) == [(None, "notify.notify")]
    on_error = re.search(rf"\b{action}->set_on_error\((\w+)\);", main_cpp)
    assert on_error is not None
    assert '"failed"' in static_function_body(main_cpp, on_error.group(1))


def test_action_then_log(main_cpp: str) -> None:
    """The send is an if-free statement, so the action merged after it still runs.

    on_boot is built on the merged function, with no Automation and nothing that can stop it.
    """
    assert "automation_id->add_action" not in main_cpp
    body = _boot_body(main_cpp)
    assert body.index(f"{SEND}false, ") < body.index('"after action"')
    assert "return;" not in body


def test_button_on_press(main_cpp: str) -> None:
    """A press callback that only sends calls one generated function, with no objects."""
    (event, tag) = _sends(_press_body(main_cpp))
    assert _rows(main_cpp, event[1]) == [(None, "esphome.ring")]
    assert _rows(main_cpp, tag[1])[0] == (None, "esphome.tag_scanned")
    assert "TriggerForwarder" not in main_cpp
    assert "Automation<>()" not in main_cpp

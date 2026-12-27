// SPDX-FileCopyrightText: 2026 blinry <mail@blinry.org>
//
// SPDX-License-Identifier: GPL-3.0-or-later

use std::collections::HashMap;

use wayland_client::{Connection, Dispatch, Proxy, QueueHandle, WEnum, protocol::wl_registry};

use crate::river::{
    river_input_device_v1::{self, RiverInputDeviceV1, Type},
    river_input_manager_v1::{self, RiverInputManagerV1},
    river_libinput_config_v1::{self, RiverLibinputConfigV1},
    river_libinput_device_v1::{self, RiverLibinputDeviceV1, TapState},
    river_libinput_result_v1::{self, RiverLibinputResultV1},
};

mod river {
    pub extern crate wayland_client;
    pub use wayland_client::protocol::*;

    pub mod __interfaces {
        use wayland_client::protocol::__interfaces::{WL_OUTPUT_INTERFACE, wl_output_interface};
        wayland_scanner::generate_interfaces!("./protocol/river-input-management-v1.xml");
        mod libinput {
            use super::{RIVER_INPUT_DEVICE_V1_INTERFACE, river_input_device_v1_interface};
            wayland_scanner::generate_interfaces!("./protocol/river-libinput-config-v1.xml");
        }
        pub use libinput::*;
    }
    use self::__interfaces::*;

    wayland_scanner::generate_client_code!("./protocol/river-input-management-v1.xml");
    wayland_scanner::generate_client_code!("./protocol/river-libinput-config-v1.xml");
}

#[derive(Debug)]
struct Device {
    obj: RiverInputDeviceV1,
    kind: Option<WEnum<Type>>,
    name: Option<String>,
}

#[derive(Debug, Default)]
struct State {
    river_input_manager: Option<RiverInputManagerV1>,
    devices: Vec<Device>,
    config: HashMap<String, String>,
    list: bool,
    libinput_global: Option<u32>,
}

impl Dispatch<wl_registry::WlRegistry, ()> for State {
    fn event(
        state: &mut Self,
        registry: &wl_registry::WlRegistry,
        event: wl_registry::Event,
        _data: &(),
        _conn: &Connection,
        qh: &QueueHandle<Self>,
    ) {
        if let wl_registry::Event::Global {
            name,
            interface,
            version,
        } = event
        {
            match interface.as_str() {
                "river_input_manager_v1" => {
                    state.river_input_manager = Some(registry.bind::<RiverInputManagerV1, _, _>(
                        name,
                        version.min(2),
                        qh,
                        (),
                    ));
                }
                "river_libinput_config_v1" => state.libinput_global = Some(name),
                _ => {}
            }
        }
    }
}

impl Dispatch<RiverLibinputConfigV1, ()> for State {
    fn event(
        _: &mut Self,
        obj: &RiverLibinputConfigV1,
        event: river_libinput_config_v1::Event,
        _: &(),
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
        if let river_libinput_config_v1::Event::Finished = event {
            obj.destroy();
        }
    }

    wayland_client::event_created_child!(State, RiverLibinputConfigV1, [
        river_libinput_config_v1::EVT_LIBINPUT_DEVICE_OPCODE => (RiverLibinputDeviceV1, ()),
    ]);
}

fn tap_supported(event: &river_libinput_device_v1::Event) -> bool {
    matches!(event, river_libinput_device_v1::Event::TapSupport { finger_count } if *finger_count > 0)
}

impl Dispatch<RiverLibinputDeviceV1, ()> for State {
    fn event(
        _: &mut Self,
        obj: &RiverLibinputDeviceV1,
        event: river_libinput_device_v1::Event,
        _: &(),
        _: &Connection,
        qh: &QueueHandle<Self>,
    ) {
        match event {
            event if tap_supported(&event) => {
                obj.set_tap(TapState::Enabled, qh, ());
            }
            river_libinput_device_v1::Event::Removed => obj.destroy(),
            _ => {}
        }
    }
}

impl Dispatch<RiverLibinputResultV1, ()> for State {
    fn event(
        _: &mut Self,
        _: &RiverLibinputResultV1,
        event: river_libinput_result_v1::Event,
        _: &(),
        _: &Connection,
        _: &QueueHandle<Self>,
    ) {
        eprintln!("tap-to-click: {event:?}");
    }
}

impl Dispatch<RiverInputManagerV1, ()> for State {
    fn event(
        state: &mut Self,
        _proxy: &RiverInputManagerV1,
        event: <RiverInputManagerV1 as Proxy>::Event,
        _data: &(),
        _conn: &Connection,
        _qh: &QueueHandle<Self>,
    ) {
        if let river_input_manager_v1::Event::InputDevice { id } = event {
            state.devices.push(Device {
                obj: id,
                kind: None,
                name: None,
            });
        }
    }

    wayland_client::event_created_child!(State, RiverInputManagerV1, [
        river::river_input_manager_v1::EVT_INPUT_DEVICE_OPCODE => (RiverInputDeviceV1, ()),
    ]);
}

impl Dispatch<RiverInputDeviceV1, ()> for State {
    fn event(
        state: &mut Self,
        obj: &RiverInputDeviceV1,
        event: river_input_device_v1::Event,
        _data: &(),
        _conn: &Connection,
        _qh: &QueueHandle<Self>,
    ) {
        match event {
            river_input_device_v1::Event::Removed => {
                // A seat survives removal of one device in a pair.
                obj.destroy();
                state.devices.retain(|d| d.obj != *obj);
            }
            river_input_device_v1::Event::Type { _type: r#type } => {
                let device = state.devices.iter_mut().find(|d| &d.obj == obj);
                let Some(device) = device else { return };
                device.kind = Some(r#type);
            }
            river_input_device_v1::Event::Name { name } => {
                let device = state.devices.iter_mut().find(|d| &d.obj == obj);
                let Some(device) = device else { return };

                if state.list {
                    println!("{name}");
                } else if let Some(seat) = state.config.get(&name) {
                    println!("assigning {name} to {seat}");
                    device.obj.assign_to_seat(seat.clone());
                } else {
                    println!("leaving {name} on default seat");
                }
                device.name = Some(name);
            }
            river_input_device_v1::Event::Done => {}
        }
    }
}

fn parse_seats(text: &str) -> Result<HashMap<String, String>, String> {
    let mut map = HashMap::new();
    for (i, line) in text.lines().enumerate() {
        if line.trim().is_empty() || line.starts_with('#') {
            continue;
        }
        let error = || format!("invalid or duplicate device at seats.conf line {}", i + 1);
        let (seat, name) = line.split_once('=').ok_or_else(error)?;
        if !matches!(
            seat,
            "seat-a" | "seat-b" | "seat-c" | "seat-d" | "seat-e" | "seat-f"
        ) || name.is_empty()
            || map.insert(name.into(), seat.into()).is_some()
        {
            return Err(error());
        }
    }
    Ok(map)
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    // Queue up a get_registry event.
    let conn = Connection::connect_to_env()?;

    let mut event_queue = conn.new_event_queue();
    let registry = conn.display().get_registry(&event_queue.handle(), ());

    // Initial state
    let mut state = State::default();

    let mode = std::env::args().nth(1);
    state.list = mode.as_deref() == Some("--list");
    let tap_only = mode.as_deref() == Some("--tap-only");
    if !state.list && !tap_only {
        let config = std::env::var("XDG_CONFIG_HOME")
            .unwrap_or_else(|_| format!("{}/.config", std::env::var("HOME").unwrap()));
        let path = std::path::Path::new(&config).join("river/seats.conf");
        let text = match std::fs::read_to_string(path) {
            Ok(text) => text,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                include_str!("../../session/seats.conf").to_owned()
            }
            Err(e) => return Err(e.into()),
        };
        state.config = parse_seats(&text)?;
    }

    // Roundtrip to process the get_registry event and bind interfaces.
    event_queue.roundtrip(&mut state)?;

    if state.river_input_manager.is_none() {
        eprintln!("river_input_manager_v1 global not found! Is river running?");
        std::process::exit(1);
    }

    // Bind after the input manager so libinput events can reference its devices.
    if !state.list
        && let Some(name) = state.libinput_global
    {
        registry.bind::<RiverLibinputConfigV1, _, _>(name, 1, &event_queue.handle(), ());
    }

    // Create each configured seat before assigning the devices reported
    // by the first registry roundtrip. Unplugging a mouse keeps its keyboard.
    let mut seats: Vec<_> = state.config.values().collect();
    seats.sort();
    seats.dedup();
    for seat in seats {
        state
            .river_input_manager
            .as_ref()
            .unwrap()
            .create_seat(seat.clone());
    }
    event_queue.roundtrip(&mut state)?;
    if tap_only {
        event_queue.roundtrip(&mut state)?;
        return Ok(());
    }
    if state.list {
        return Ok(());
    }
    loop {
        event_queue.blocking_dispatch(&mut state)?;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn enable_only_supported_taps() {
        use river_libinput_device_v1::Event;
        assert!(tap_supported(&Event::TapSupport { finger_count: 3 }));
        assert!(!tap_supported(&Event::TapSupport { finger_count: 0 }));
        assert!(!tap_supported(&Event::Removed));
    }

    #[test]
    fn pairs_and_extra_seats() {
        let map = parse_seats("seat-a=Mouse 1\nseat-a=Keyboard\nseat-f=Other").unwrap();
        assert_eq!(map["Mouse 1"], map["Keyboard"]);
        assert_eq!(map["Other"], "seat-f");
        assert!(parse_seats("seat-a=Mouse\nseat-b=Mouse").is_err());
        assert!(parse_seats("seat-x=Mouse").is_err());
    }
}

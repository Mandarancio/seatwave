// SPDX-FileCopyrightText: 2026 blinry <mail@blinry.org>
//
// SPDX-License-Identifier: GPL-3.0-or-later

use std::collections::HashMap;

use wayland_client::{Connection, Dispatch, Proxy, QueueHandle, WEnum, protocol::wl_registry};

use crate::river::{
    river_input_device_v1::{self, RiverInputDeviceV1, Type},
    river_input_manager_v1::{self, RiverInputManagerV1},
};

mod river {
    pub extern crate wayland_client;
    pub use wayland_client::protocol::*;

    pub mod __interfaces {
        use wayland_client::protocol::__interfaces::{WL_OUTPUT_INTERFACE, wl_output_interface};
        wayland_scanner::generate_interfaces!("./protocol/river-input-management-v1.xml");
    }
    use self::__interfaces::{RIVER_INPUT_DEVICE_V1_INTERFACE, RIVER_INPUT_MANAGER_V1_INTERFACE};

    wayland_scanner::generate_client_code!("./protocol/river-input-management-v1.xml");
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
            && interface == "river_input_manager_v1"
        {
            state.river_input_manager =
                Some(registry.bind::<RiverInputManagerV1, _, _>(name, version, qh, ()));
        }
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
            dbg!("New device", &id);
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
                let seat = state
                    .devices
                    .iter()
                    .find(|d| d.obj == *obj)
                    .unwrap()
                    .name
                    .as_ref()
                    .unwrap()
                    .clone();

                state
                    .river_input_manager
                    .as_ref()
                    .expect("river_input_manager_v1 not advertised")
                    .destroy_seat(seat);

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

                let seat = state
                    .config
                    .get(&name)
                    .unwrap_or(&"default".to_string()).clone();

                state
                    .river_input_manager
                    .as_ref()
                    .expect("river_input_manager_v1 not advertised")
                    .create_seat(seat.clone());

                println!("assigning {} to seat {}", &name, &seat);
                device.obj.assign_to_seat(seat);

                device.name = Some(name);
            }
            river_input_device_v1::Event::Done => {}
        }
    }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    // Queue up a get_registry event.
    let conn = Connection::connect_to_env()?;
    let display = conn.display();

    dbg!(&display);

    let mut event_queue = conn.new_event_queue();
    let _registry = display.get_registry(&event_queue.handle(), ());

    // Initial state
    let mut state = State::default();

    // seat A: the Logitech wireless set; seat B: the Kensington set
    for dev in [
        "Logitech Wireless Mouse",
        "Logitech Wireless Keyboard PID:4023",
    ] {
        state.config.insert(dev.to_string(), "seat-a".to_string());
    }
    for dev in ["KB150 KB & MS Mouse", "KB150 KB & MS "] {
        state.config.insert(dev.to_string(), "seat-b".to_string());
    }

    // Roundtrip to process the get_registry event and bind interfaces.
    event_queue.roundtrip(&mut state)?;

    if state.river_input_manager.is_none() {
        eprintln!("river_input_manager_v1 global not found! Is river running?");
        std::process::exit(1);
    }

    event_queue.roundtrip(&mut state).unwrap();

    loop {
        event_queue.blocking_dispatch(&mut state).unwrap();
        println!("loop");
    }
}

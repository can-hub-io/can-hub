//! Length checks for the names a request carries. The admin wire fields are
//! fixed-size; a name that does not fit is refused here instead of reaching the
//! hub cut short under a name nobody typed.

use crate::protocol::admin::{AGENT_NAME_MAX, FINGERPRINT_HEX_MAX, GROUP_NAME_MAX, INTERFACE_NAME_MAX};

use super::dtos::BridgeEndpointDto;
use super::error::ApiError;

pub(crate) fn agent(name: &str) -> Result<(), ApiError> {
    fits("agent name", name, AGENT_NAME_MAX)
}

pub(crate) fn interface(name: &str) -> Result<(), ApiError> {
    fits("interface name", name, INTERFACE_NAME_MAX)
}

pub(crate) fn group(name: &str) -> Result<(), ApiError> {
    fits("group name", name, GROUP_NAME_MAX)
}

pub(crate) fn fingerprint(value: &str) -> Result<(), ApiError> {
    fits("fingerprint", value, FINGERPRINT_HEX_MAX)
}

pub(crate) fn bus(agent_name: &str, interface_name: &str) -> Result<(), ApiError> {
    agent(agent_name)?;
    interface(interface_name)
}

pub(crate) fn endpoint(endpoint: &BridgeEndpointDto) -> Result<(), ApiError> {
    bus(&endpoint.agent_name, &endpoint.interface_name)
}

fn fits(what: &str, value: &str, max: usize) -> Result<(), ApiError> {
    if value.len() > max {
        return Err(ApiError::BadRequest(format!("{what} is at most {max} characters, got {}", value.len())));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn refusal(checked: Result<(), ApiError>) -> String {
        match checked {
            Err(ApiError::BadRequest(message)) => message,
            Err(_) => "another error".into(),
            Ok(()) => "accepted".into(),
        }
    }

    #[test]
    fn an_interface_name_that_fills_the_field_fits() {
        assert!(interface(&"n".repeat(INTERFACE_NAME_MAX)).is_ok());
    }

    #[test]
    fn a_longer_interface_name_is_refused_naming_the_limit() {
        let message = refusal(interface("an-interface-name-far-too-long"));

        assert_eq!(message, "interface name is at most 15 characters, got 30");
    }

    #[test]
    fn every_name_kind_has_its_own_limit() {
        assert!(agent(&"a".repeat(AGENT_NAME_MAX)).is_ok());
        assert!(agent(&"a".repeat(AGENT_NAME_MAX + 1)).is_err());
        assert!(group(&"g".repeat(GROUP_NAME_MAX + 1)).is_err());
        assert!(fingerprint(&"f".repeat(FINGERPRINT_HEX_MAX + 1)).is_err());
    }

    #[test]
    fn a_bridge_endpoint_checks_both_names() {
        let endpoint_dto = BridgeEndpointDto { agent_name: "bench".into(), interface_name: "can0-but-much-longer".into() };

        assert!(endpoint(&endpoint_dto).is_err());
    }

    #[test]
    fn length_counts_the_bytes_the_wire_holds() {
        assert!(interface(&"é".repeat(8)).is_err());
    }
}

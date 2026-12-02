#!/bin/sh
#
# AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# The sipp image's entrypoint. sipp answers every challenge in a run with one URI, its -auth_uri, or else
# sip:<remote ip>:<port>, which the node refuses: the digest uri is the Request-URI (RFC 2617 3.2.2.5, RFC 3261
# 22.4). This works out the Request-URI a scenario's challenged requests carry, from the scenario's name and its
# CSV's first line (domain;user;password;other user), and passes it unless the run gives one.

scenario=""
csv=""
given=""
previous=""
for argument in "$@"; do
  case "${previous}" in
    -sf) scenario="${argument}" ;;
    -inf) csv="${argument}" ;;
  esac
  [ "${argument}" = "-auth_uri" ] && given=yes
  previous="${argument}"
done

if [ -z "${given}" ] && [ -n "${csv}" ] && [ -r "${csv}" ]; then
  line=$(sed -n 2p "${csv}")
  domain=$(printf '%s' "${line}" | cut -d';' -f1)
  user=$(printf '%s' "${line}" | cut -d';' -f2)
  other=$(printf '%s' "${line}" | cut -d';' -f4)
  case "$(basename "${scenario}")" in
    register*.xml | deregister.xml) uri="${domain}" ;;
    presence_publish.xml) uri="${user}@${domain}" ;;
    *) if [ -n "${other}" ]; then uri="${other}@${domain}"; else uri="${domain}"; fi ;;
  esac
  set -- -auth_uri "${uri}" "$@"
fi

exec sipp "$@"

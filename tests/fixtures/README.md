# Test fixtures

`profile-car/profile.json` is a synthetic schema-2 vehicle profile for an automatic car. It exists
to exercise the profile loader, the electrical circuit solver and the controllers that read wired
inputs.

**What is invented.** The vehicle does not exist. Its body, engine and gearbox figures, component
positions, load and wiring resistances, fuse ratings, thresholds, sensor characteristics and
manufacturer-specific trouble codes were made up for these tests: plausible, mutually consistent,
and not taken from any vehicle's documentation. A value may match a real one by coincidence,
particularly standard fuse sizes and round resistances.

**What is generic.** 5 V sensor references, the 2.5 V average of a pulse train, standard trouble
codes, and component names follow common practice or the application's own contract.

**What is not original.** The circuit layout (which branch feeds which) was simplified from a real
car's wiring before the names and values were replaced. Treat it as a training circuit, not as a
wiring diagram.

## Evidence records

Every record names the single source `fixture`, which points back to this file. No record has the
status `documented`, because nothing here comes from documentation:

- `estimated`: an invented value.
- `derived`: calculated from other invented values. The `note` gives the inputs: wheel centres from
  the track, wheelbase and wheel radius, lamp resistances from their wattage, the alternator's
  source resistance from its rating, thermistor curves from a beta model, and the air flow curve
  from a hot-wire formula.

## Changing values

The tests read their expected values from the profile, so most numbers can change freely. Keep the
derived values in step with their inputs. A few properties matter to the tests:

- the tank holds more than 63.75 l, the most the 8-bit `FuelLevel` signal can carry;
- there are five forward gears, one fewer than the generic car has;
- the parameters differ from the generic car's, so a test cannot pass on the defaults;
- `profile-car/lessons/01-profile-baseline.json` fills the tank and repeats its size.

`profile-car/lessons/` holds lessons that the tests run on that profile. Never copy values from a
manufacturer's documentation or from a private profile into this folder.

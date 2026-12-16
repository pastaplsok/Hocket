// The device start tests' main: JUCE's message manager for the whole run; each
// test makes its own Tracktion Engine, one at a time.

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <juce_events/juce_events.h>

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    return doctest::Context (argc, argv).run();
}

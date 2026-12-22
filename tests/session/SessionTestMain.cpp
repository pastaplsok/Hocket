// The session tests' main: JUCE's message manager for the whole run.

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <juce_events/juce_events.h>

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    return doctest::Context (argc, argv).run();
}

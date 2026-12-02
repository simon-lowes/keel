# Third-party software

Keel uses only permissively licensed code (or bought licences). Nothing here is
GPL.

| Dependency | Version | Licence | Use |
|---|---|---|---|
| [JUCE](https://github.com/juce-framework/JUCE) | 9.0.4 | JUCE Starter / commercial licence (not AGPL) | Plug-in wrappers, GUI |
| [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions) | 7adee3a | MIT | CLAP format |
| [Catch2](https://github.com/catchorg/Catch2) | 3.9.1 | BSL-1.0 | Tests only, not shipped |
| [pluginval](https://github.com/Tracktion/pluginval) | 1.0.4 | GPL-3.0 | CI test tool only, never shipped |

Algorithms implemented from public literature (no code copied):

- Sliding-window minimum: D. Lemire, "Streaming Maximum-Minimum Filter Using
  No More than Three Comparisons per Element", 2006.

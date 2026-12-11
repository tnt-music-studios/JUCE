/*
  ==============================================================================

   This file is part of the JUCE framework.
   Copyright (c) Raw Material Software Limited

   JUCE is an open source framework subject to commercial or open source
   licensing.

   By downloading, installing, or using the JUCE framework, or combining the
   JUCE framework with any other source code, object code, content or any other
   copyrightable work, you agree to the terms of the JUCE End User Licence
   Agreement, and all incorporated terms including the JUCE Privacy Policy and
   the JUCE Website Terms of Service, as applicable, which will bind you. If you
   do not agree to the terms of these agreements, we will not license the JUCE
   framework to you, and you must discontinue the installation or download
   process and cease use of the JUCE framework.

   JUCE End User Licence Agreement: https://juce.com/legal/juce-9-licence/
   JUCE Privacy Policy: https://juce.com/juce-privacy-policy
   JUCE Website Terms of Service: https://juce.com/juce-website-terms-of-service/

   Or:

   You may also use this code under the terms of the AGPLv3:
   https://www.gnu.org/licenses/agpl-3.0.en.html

   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL
   WARRANTIES, WHETHER EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF
   MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE, ARE DISCLAIMED.

  ==============================================================================
*/

namespace juce
{

// There's only one keyboard, so a pinned tip is shared by all the windows that show pinned tips.
struct TooltipWindow::PinnedTip
{
    Component::SafePointer<Component> component;

    // The mouse position when the tip was pinned, or nullopt if the mouse has moved since then
    std::optional<Point<float>> mousePosition;

    // When the tip was pinned, if it waits the same delay as a tip for the hovering mouse, or
    // nullopt if it shows at once
    std::optional<uint32> timePinned;

    static PinnedTip& get()
    {
        static PinnedTip pinnedTip;
        return pinnedTip;
    }

    static Array<TooltipWindow*>& getWindows()
    {
        static Array<TooltipWindow*> windows;
        return windows;
    }
};

TooltipWindow::TooltipWindow (Component* parentComp, int delayMs)
    : Component ("tooltip"),
      millisecondsBeforeTipAppears (delayMs)
{
    setAlwaysOnTop (true);
    setOpaque (true);
    setAccessible (false);

    if (parentComp != nullptr)
        parentComp->addChildComponent (this);

    auto& desktop = Desktop::getInstance();

    if (desktop.getMainMouseSource().canHover())
    {
        desktop.addGlobalMouseListener (this);
        startTimer (timerIntervalMs);
    }
}

TooltipWindow::~TooltipWindow()
{
    hideTip();
    Desktop::getInstance().removeGlobalMouseListener (this);
    PinnedTip::getWindows().removeFirstMatchingValue (this);
}

void TooltipWindow::setMillisecondsBeforeTipAppears (const int newTimeMs) noexcept
{
    millisecondsBeforeTipAppears = newTimeMs;
}

void TooltipWindow::paint (Graphics& g)
{
    getLookAndFeel().drawTooltip (g, tipShowing, getWidth(), getHeight());
}

void TooltipWindow::mouseEnter (const MouseEvent& e)
{
    if (e.eventComponent == this)
        hideTip();
}

void TooltipWindow::mouseDown (const MouseEvent& e)
{
    if (isVisible())
        dismissalMouseEventOccurred = true;

    if (showsPinnedTips)
    {
        auto* pressed = e.eventComponent;
        pinTo (pressed != nullptr && ! pressed->isEnabled() ? pressed : nullptr, true);
    }
}

void TooltipWindow::mouseWheelMove (const MouseEvent&, const MouseWheelDetails&)
{
    if (isVisible())
        dismissalMouseEventOccurred = true;

    if (showsPinnedTips)
        pinTo (nullptr);
}

void TooltipWindow::updatePosition (const String& tip, Point<int> pos, Rectangle<int> parentArea,
                                    Rectangle<int> areaToKeepClear)
{
    auto bounds = getLookAndFeel().getTooltipBounds (tip, pos, parentArea);

    if (! areaToKeepClear.isEmpty())
    {
        // A pinned tip sits just below its component, or just above it if there's no room below
        constexpr int gap = 6;
        bounds.setPosition (areaToKeepClear.getX(), areaToKeepClear.getBottom() + gap);

        if (bounds.getBottom() > parentArea.getBottom())
            bounds.setY (areaToKeepClear.getY() - gap - bounds.getHeight());

        bounds = bounds.constrainedWithin (parentArea);
    }

    setBounds (bounds);
    setVisible (true);
}

#if JUCE_DEBUG
static Array<TooltipWindow*> activeTooltipWindows;
#endif

void TooltipWindow::displayTip (Point<int> screenPos, const String& tip)
{
    jassert (tip.isNotEmpty());

    displayTipInternal (screenPos, tip, ShownManually::yes);
}

void TooltipWindow::displayTipInternal (Point<int> screenPos, const String& tip, ShownManually shownManually,
                                        Rectangle<int> screenAreaToKeepClear)
{
    if (! reentrant)
    {
        ScopedValueSetter<bool> setter (reentrant, true, false);

        if (tipShowing != tip)
        {
            tipShowing = tip;
            repaint();
        }

        if (auto* parent = getParentComponent())
        {
            updatePosition (tip, parent->getLocalPoint (nullptr, screenPos),
                            parent->getLocalBounds(),
                            parent->getLocalArea (nullptr, screenAreaToKeepClear));
        }
        else
        {
            const auto physicalPos = detail::ScalingHelpers::scaledScreenPosToUnscaled (screenPos);
            const auto scaledPos = detail::ScalingHelpers::unscaledScreenPosToScaled (*this, physicalPos);
            const auto physicalArea = detail::ScalingHelpers::scaledScreenPosToUnscaled (screenAreaToKeepClear);
            const auto scaledArea = detail::ScalingHelpers::unscaledScreenPosToScaled (*this, physicalArea);
            updatePosition (tip, scaledPos, Desktop::getInstance().getDisplays().getDisplayForPoint (screenPos.toFloat())->userBounds.getLargestIntegerWithin(), scaledArea);

            addToDesktop (DesktopWindowOptions().withStyleFlags (ComponentPeer::windowHasDropShadow
                                                                 | ComponentPeer::windowIsTemporary
                                                                 | ComponentPeer::windowIgnoresKeyPresses
                                                                 | ComponentPeer::windowIgnoresMouseClicks)
                                                .withAssociatedComponent (lastComponentUnderMouse.getComponent()));
        }

       #if JUCE_DEBUG
        activeTooltipWindows.addIfNotAlreadyThere (this);

        auto* parent = getParentComponent();

        for (auto* w : activeTooltipWindows)
        {
            if (w != nullptr && w != this && w->tipShowing == tipShowing && w->getParentComponent() == parent)
            {
                // Looks like you have more than one TooltipWindow showing the same tip.
                // Be careful not to create more than one instance of this class with the
                // same parent component!
                jassertfalse;
            }
        }
       #endif

        toFront (false);
        manuallyShownTip = shownManually == ShownManually::yes ? tip : String();
        dismissalMouseEventOccurred = false;
    }
}

String TooltipWindow::getTipFor (Component& c)
{
    if (detail::WindowingHelpers::isForegroundOrEmbeddedProcess (&c)
         && ! ModifierKeys::getCurrentModifiers().isAnyMouseButtonDown())
    {
        if (auto* ttc = dynamic_cast<TooltipClient*> (&c))
            if (! c.isCurrentlyBlockedByAnotherModalComponent())
                return ttc->getTooltip();
    }

    return {};
}

void TooltipWindow::hideTip()
{
    if (isVisible() && ! reentrant)
    {
        tipShowing = {};
        manuallyShownTip = {};
        dismissalMouseEventOccurred = false;
        pinnedTipArea.reset();

        removeFromDesktop();
        setVisible (false);

        lastHideTime = Time::getApproximateMillisecondCounter();

       #if JUCE_DEBUG
        activeTooltipWindows.removeAllInstancesOf (this);
       #endif
    }
}

float TooltipWindow::getDesktopScaleFactor() const
{
    if (lastComponentUnderMouse != nullptr)
        return Component::getApproximateScaleFactorForComponent (lastComponentUnderMouse);

    return Component::getDesktopScaleFactor();
}

std::unique_ptr<AccessibilityHandler> TooltipWindow::createAccessibilityHandler()
{
    return createIgnoredAccessibilityHandler (*this);
}

bool TooltipWindow::pinTo (Component* componentToPin, bool showAtOnce)
{
    if (PinnedTip::getWindows().isEmpty())
        return false;

    auto& pinnedTip = PinnedTip::get();

    if (componentToPin == nullptr && ! pinnedTip.mousePosition.has_value())
        return false;

    auto& windows = PinnedTip::getWindows();
    const auto wasShowing = std::any_of (windows.begin(), windows.end(), [] (auto* w) { return w->pinnedTipArea.has_value(); });

    pinnedTip.component = componentToPin;
    pinnedTip.mousePosition = Desktop::getInstance().getMainMouseSource().getScreenPosition();
    pinnedTip.timePinned = showAtOnce ? std::nullopt : std::make_optional (Time::getApproximateMillisecondCounter());

    for (auto* w : Array<TooltipWindow*> (windows))
        w->updatePinnedTip();

    return wasShowing;
}

Component* TooltipWindow::getPinnedComponent() noexcept
{
    return PinnedTip::getWindows().isEmpty() ? nullptr : PinnedTip::get().component.getComponent();
}

void TooltipWindow::setShowsPinnedTips (bool shouldShowPinnedTips)
{
    showsPinnedTips = shouldShowPinnedTips;

    if (shouldShowPinnedTips)
    {
        PinnedTip::getWindows().addIfNotAlreadyThere (this);

        if (! isTimerRunning())
            startTimer (timerIntervalMs);
    }
    else
    {
        PinnedTip::getWindows().removeFirstMatchingValue (this);

        if (pinnedTipArea.has_value())
            hideTip();
    }
}

bool TooltipWindow::mouseHasMovedFrom (Point<float> screenPositionWhenPinned)
{
    return Desktop::getInstance().getMainMouseSource().getScreenPosition().getDistanceFrom (screenPositionWhenPinned) > 2.0f;
}

bool TooltipWindow::updatePinnedTip()
{
    auto& pinnedTip = PinnedTip::get();

    // the mouse moving takes the tips back from whatever pinned them
    if (pinnedTip.mousePosition.has_value() && mouseHasMovedFrom (*pinnedTip.mousePosition))
        pinnedTip = {};

    if (! pinnedTip.mousePosition.has_value())
    {
        if (pinnedTipArea.has_value())
            hideTip();

        return false;
    }

    const auto delayHasPassed = ! pinnedTip.timePinned.has_value()
                             || Time::getApproximateMillisecondCounter() - *pinnedTip.timePinned >= (uint32) millisecondsBeforeTipAppears;

    auto* c = pinnedTip.component.getComponent();
    const auto tip = delayHasPassed && c != nullptr && c->isShowing() && (getParentComponent() == nullptr || c->getPeer() == getPeer())
                   ? getTipFor (*c)
                   : String();

    if (tip.isEmpty())
    {
        hideTip();
    }
    else if (const auto area = c->getScreenBounds(); area != pinnedTipArea || tip != tipShowing)
    {
        lastComponentUnderMouse = c; // the tip window is scaled for and opened from this component
        displayTipInternal (area.getBottomLeft(), tip, ShownManually::no, area);
        pinnedTipArea = area;
    }

    return true;
}

void TooltipWindow::timerCallback()
{
    if (showsPinnedTips && updatePinnedTip())
        return;

    const auto mouseSource = Desktop::getInstance().getMainMouseSource();
    auto* newComp = mouseSource.isTouch() ? nullptr : mouseSource.getComponentUnderMouse();

    if (manuallyShownTip.isNotEmpty())
    {
        if (dismissalMouseEventOccurred || newComp == nullptr)
            hideTip();

        return;
    }

    if (newComp == nullptr || getParentComponent() == nullptr || newComp->getPeer() == getPeer())
    {
        const auto newTip = newComp != nullptr ? getTipFor (*newComp) : String();

        const auto mousePos = mouseSource.getScreenPosition();
        const auto mouseMovedQuickly = (mousePos.getDistanceFrom (lastMousePos) > 12);
        lastMousePos = mousePos;

        const auto tipChanged = (newTip != lastTipUnderMouse || newComp != lastComponentUnderMouse);
        const auto now = Time::getApproximateMillisecondCounter();

        lastComponentUnderMouse = newComp;
        lastTipUnderMouse = newTip;

        if (tipChanged || dismissalMouseEventOccurred || mouseMovedQuickly)
            lastCompChangeTime = now;

        const auto showTip = [this, &mouseSource, &mousePos, &newTip]
        {
            if (mouseSource.getLastMouseDownPosition() != lastMousePos)
                displayTipInternal (mousePos.roundToInt(), newTip, ShownManually::no);
        };

        if (isVisible() || now < lastHideTime + 500)
        {
            // if a tip is currently visible (or has just disappeared), update to a new one
            // immediately if needed
            if (newComp == nullptr || dismissalMouseEventOccurred || newTip.isEmpty())
                hideTip();
            else if (tipChanged)
                showTip();
        }
        else
        {
            // if there isn't currently a tip, but one is needed, only let it appear after a timeout
            if (newTip.isNotEmpty()
                && newTip != tipShowing
                && now > lastCompChangeTime + (uint32) millisecondsBeforeTipAppears)
            {
                showTip();
            }
        }
    }
}

} // namespace juce

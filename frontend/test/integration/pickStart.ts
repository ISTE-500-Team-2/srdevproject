import {fireEvent,screen} from '@testing-library/react';
import {calendarDayName,clickCalendarDay} from '../../src/testing/calendar';

type Scope = {queryByRole:typeof screen.queryByRole;getByRole:typeof screen.getByRole;getByLabelText:typeof screen.getByLabelText};

/**
 * Picks `start` in the day-and-time picker inside `scope`: moves up to 12 months
 * forward until the day button (named like "Thu, Nov 12, 2026") is shown, clicks
 * it, then types the start's local HH:MM into the "Start time" input.
 */
export const pickStart=(scope:Scope,start:Date)=>{
  clickCalendarDay(scope,calendarDayName(start));
  fireEvent.change(scope.getByLabelText('Start time'),{target:{value:`${String(start.getHours()).padStart(2,"0")}:${String(start.getMinutes()).padStart(2,"0")}`}});
};

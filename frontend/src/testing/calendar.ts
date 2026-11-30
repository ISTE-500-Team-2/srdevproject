import { fireEvent, screen } from '@testing-library/react';

type Scope = Pick<typeof screen, 'queryByRole' | 'getByRole'>;

/** The name MonthCalendar gives a day's button, like "Tue, Dec 1, 2026". */
export const calendarDayName = (day: Date, timeZone?: string) =>
  day.toLocaleDateString('en-US', { weekday: 'short', month: 'short', day: 'numeric', year: 'numeric', timeZone });

/**
 * Clicks the day button named `name` in the month calendar inside `scope`, first moving up to 12
 * months forward until it is shown. A day a few days ahead is next month's at the end of a month.
 */
export function clickCalendarDay(scope: Scope, name: string) {
  for (let i = 0; i < 12 && !scope.queryByRole('button', { name }); i++)
    fireEvent.click(scope.getByRole('button', { name: 'Next month' }));
  fireEvent.click(scope.getByRole('button', { name }));
}

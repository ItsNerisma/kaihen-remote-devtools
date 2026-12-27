export const ExitCode = Object.freeze({
  success: 0,
  failure: 1,
  usage: 2,
  /** The command ran, but part of the result is unknown. */
  incomplete: 3,
});

/** A failure the user can act on. `code` is stable and appears in JSON output. */
export class CliError extends Error {
  constructor(code, message, exitCode = ExitCode.failure) {
    super(message);
    this.name = 'CliError';
    this.code = code;
    this.exitCode = exitCode;
  }
}

export function usageError(message) {
  return new CliError('usage', message, ExitCode.usage);
}

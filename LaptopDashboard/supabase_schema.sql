-- -----------------------------------------------------------------------------
-- UWBG Power Converter -- public telemetry schema for Supabase
--
-- WHAT: Two tables -- telemetry_latest (one row, the current snapshot) and
--       telemetry_history (append-only, for trend charts on the public
--       page). Both store the Giga's own /api/status JSON shape verbatim
--       in a `data` jsonb column, so the public page renders the exact
--       same fields the touchscreen/local dashboard already show, no
--       separate schema to keep in sync.
--
-- HOW TO RUN: Supabase dashboard -> SQL Editor -> paste this whole file -> Run.
--       Safe to re-run (uses IF NOT EXISTS / OR REPLACE throughout).
--
-- SECURITY MODEL: Row Level Security is ON for both tables, with a SELECT
--       policy open to everyone (`anon`), and NO insert/update/delete
--       policy for anon at all. Writes only ever happen via the separate
--       service_role key (LaptopDashboard/supabase_push.py), which
--       bypasses RLS entirely by Supabase's own design -- so the anon key
--       embedded in the public page can read, but can never write, no
--       matter who has that key.
-- -----------------------------------------------------------------------------

create table if not exists public.telemetry_latest (
  id int primary key default 1,
  data jsonb not null,
  updated_at timestamptz not null default now(),
  constraint telemetry_latest_is_singleton check (id = 1)
);

create table if not exists public.telemetry_history (
  id bigint generated always as identity primary key,
  data jsonb not null,
  created_at timestamptz not null default now()
);

-- Speeds up the public page's "last N hours" history queries.
create index if not exists telemetry_history_created_at_idx
  on public.telemetry_history (created_at desc);

alter table public.telemetry_latest enable row level security;
alter table public.telemetry_history enable row level security;

drop policy if exists "public can read latest" on public.telemetry_latest;
create policy "public can read latest"
  on public.telemetry_latest for select
  to anon
  using (true);

drop policy if exists "public can read history" on public.telemetry_history;
create policy "public can read history"
  on public.telemetry_history for select
  to anon
  using (true);

-- Deliberately no insert/update/delete policy for `anon` on either table --
-- the public page's anon key can only ever SELECT.

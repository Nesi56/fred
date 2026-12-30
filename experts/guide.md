How experts work in a project folder:

- An expert is a folder with one job: `stages/01_name/`, `stages/02_name/` and so on. The numbers are the order. The name says the job in a word or two.
- Its `CONTEXT.md` is its contract, 200 to 500 tokens long. It has a title, `# 01_name - the job in five words`, then a line `One job: ...`, then these headings:
  - `## Inputs`: a list. Each file is an exact path in backticks, relative to the expert's own folder, marked "Working (this run)" or "Reference (every run)". Below the list, a line `Do NOT load: ...`.
  - `## Process`: short numbered steps. The first one stops if something is missing.
  - `## Outputs`: such as "- `plan.md` -> `output/`".
  - `## Check`: one concrete act that shows the result is good. It begins with "A person", with "Fred", or with a command in backticks. Where another expert has to put a failure right, it ends with "A failure goes back to `02_name`."
- Results go to the expert's `output/` folder. The next expert reads them there, as `../01_name/output/plan.md`.
- Beside the results of an expert that changes other files of the project, Fred puts `changes.diff` himself. It shows every line that really changed, so that expert's check compares it with what was asked for.
- What holds for every run is written once, in `_shared/`, and the contracts point to it.
- `AGENTS.md` in the project folder is the entry: what the project is, which folder holds what, and where to begin for what. At most 60 lines.
- An expert should have to read less than about 6,000 tokens. Split the job if it needs more. Make two experts one if they always work together. Three to five are usually enough.

Do this in two steps.
1. Look at what is here: the list of files, then at most five of them. Answer with a proposal and write no files yet: a table with the folder, job, inputs, outputs and check of each expert, and what belongs in `_shared/`. Leave existing files where they are. Ask what you need to know.
2. Once the user agrees, write the files.

/-!
# exact_types, the bounds of a value with no exact fraction

`includes/base/exact_types/bounds/exact_bounds.c` holds a value between two integers at one power of two. The proofs
here are on the numbers. `Divide` proves that the division of the C gives the quotient and the rest that they use.

- `step`, `rootLoop`. The loop of `bounds_integer_root`: Newton's step from a guess, while the step goes down.
- `cross_le`, `le_step`, `square_le_of_stop`. No step goes below a number whose square is at or below the value, and
  the square of the guess where the loop stops is at or below the value.
- `rootLoop_spec`, `root_unique`. From a guess that no such number passes, the loop gives the one integer whose square
  is at or below the value with the square of the next above it. A count of steps equal to the guess bounds the loop,
  which the C does not need: each step but the last goes down.
- `start_above`, `integer_root`. The first guess, 2 to half the bits of the value rounded up, is high enough for that.
- `floor_above`, `floor_below`. The floor that `bounds_floor` gives, for a fraction of each sign.
- `floor_square`, `root_lower`, `root_upper`, `root_exact`. The two sides of `exact_bounds_root`, as squares of the
  bounds against the fraction. The bounds are equal only where the fraction times `4 ^ bits` is their square.
- `Values`, `below_sound`, `above_sound`, `equal_sound`. An order that `exact_bounds_order` gives is the order of the
  two values, for all values that the integers go into with their order.
-/

namespace ExactTypes.Bounds

/-! ## The integer root -/

/-- Newton's step for the root of `value` from `guess`. -/
def step (value guess : Nat) : Nat := (guess + value / guess) / 2

/-- The loop of `bounds_integer_root`. It keeps a step that goes down, and stops at the first that does not. -/
def rootLoop (value : Nat) : Nat → Nat → Nat
  | 0, guess => guess
  | fuel + 1, guess => if step value guess < guess then rootLoop value fuel (step value guess) else guess

/-- The product of two numbers that sum to `2 * r` is at most the square of `r`. -/
theorem cross_le (r g : Nat) : (2 * r - g) * g ≤ r * r := by
  rcases Nat.le_total g r with h | h
  · obtain ⟨d, rfl⟩ := Nat.exists_eq_add_of_le h
    have e : 2 * (g + d) - g = g + 2 * d := by omega
    rw [e]
    have left : (g + 2 * d) * g = g * g + 2 * (d * g) := by
      rw [Nat.add_mul, Nat.mul_assoc]
    have right : (g + d) * (g + d) = g * g + 2 * (d * g) + d * d := by
      rw [Nat.add_mul, Nat.mul_add, Nat.mul_add, Nat.mul_comm g d]
      omega
    omega
  · obtain ⟨d, rfl⟩ := Nat.exists_eq_add_of_le h
    rcases Nat.le_total r d with k | k
    · have e : 2 * r - (r + d) = 0 := by omega
      rw [e, Nat.zero_mul]
      exact Nat.zero_le _
    · obtain ⟨c, rfl⟩ := Nat.exists_eq_add_of_le k
      have e : 2 * (d + c) - (d + c + d) = c := by omega
      rw [e]
      have left : c * (d + c + d) = 2 * (c * d) + c * c := by
        rw [Nat.mul_add, Nat.mul_add]
        omega
      have right : (d + c) * (d + c) = d * d + 2 * (c * d) + c * c := by
        rw [Nat.add_mul, Nat.mul_add, Nat.mul_add, Nat.mul_comm d c]
        omega
      omega

/-- A step does not go below a number whose square is at or below the value. -/
theorem le_step {value guess r : Nat} (positive : 0 < guess) (h : r * r ≤ value) : r ≤ step value guess := by
  have quotient : 2 * r - guess ≤ value / guess :=
    (Nat.le_div_iff_mul_le positive).mpr (Nat.le_trans (cross_le r guess) h)
  unfold step
  omega

/-- Where the step does not go down, the square of the guess is at or below the value. -/
theorem square_le_of_stop {value guess : Nat} (positive : 0 < guess) (h : ¬ step value guess < guess) :
    guess * guess ≤ value := by
  unfold step at h
  exact (Nat.le_div_iff_mul_le positive).mp (by omega)

/-- The loop gives the integer root, from a guess at or above each number whose square is at or below the value. -/
theorem rootLoop_spec (value : Nat) (some_value : 0 < value) :
    ∀ (fuel guess : Nat), guess ≤ fuel → 0 < guess → (∀ r, r * r ≤ value → r ≤ guess) →
      rootLoop value fuel guess * rootLoop value fuel guess ≤ value ∧
        value < (rootLoop value fuel guess + 1) * (rootLoop value fuel guess + 1) := by
  intro fuel
  induction fuel with
  | zero =>
    intro guess bound positive _
    omega
  | succ fuel ih =>
    intro guess bound positive above
    unfold rootLoop
    by_cases h : step value guess < guess
    · rw [ite_eq_left h]
      have one : 1 ≤ step value guess := le_step positive (by omega)
      exact ih (step value guess) (by omega) (by omega) (fun r hr => le_step positive hr)
    · rw [ite_eq_right h]
      refine ⟨square_le_of_stop positive h, ?_⟩
      rcases Nat.lt_or_ge value ((guess + 1) * (guess + 1)) with k | k
      · exact k
      · have := above (guess + 1) k
        omega

/-- The first guess of the C is above each number whose square is at or below the value: 2 to half its bits, up. -/
theorem start_above {value bits r : Nat} (fits : value < 2 ^ bits) (h : r * r ≤ value) :
    r ≤ 2 ^ ((bits + 1) / 2) := by
  rcases Nat.lt_or_ge (2 ^ ((bits + 1) / 2)) r with k | k
  · have squares := Nat.mul_le_mul (Nat.le_of_lt k) (Nat.le_of_lt k)
    rw [← Nat.pow_add] at squares
    have wide : 2 ^ bits ≤ 2 ^ ((bits + 1) / 2 + (bits + 1) / 2) :=
      Nat.pow_le_pow_right (by omega) (by omega)
    omega
  · exact k

/-- `bounds_integer_root` on a value of `bits` bits: the integer root. -/
theorem integer_root {value bits : Nat} (some_value : 0 < value) (fits : value < 2 ^ bits) :
    let guess := 2 ^ ((bits + 1) / 2)
    rootLoop value guess guess * rootLoop value guess guess ≤ value ∧
      value < (rootLoop value guess guess + 1) * (rootLoop value guess guess + 1) :=
  rootLoop_spec value some_value _ _ (Nat.le_refl _) (Nat.pow_pos (by omega)) (fun _ h => start_above fits h)

/-- One integer alone has its square at or below the value and the square of the next above it. -/
theorem root_unique {value a b : Nat} (a_low : a * a ≤ value) (a_high : value < (a + 1) * (a + 1))
    (b_low : b * b ≤ value) (b_high : value < (b + 1) * (b + 1)) : a = b := by
  rcases Nat.lt_trichotomy a b with h | h | h
  · have := Nat.mul_le_mul (Nat.succ_le_of_lt h) (Nat.succ_le_of_lt h)
    simp only [Nat.succ_eq_add_one] at this
    omega
  · exact h
  · have := Nat.mul_le_mul (Nat.succ_le_of_lt h) (Nat.succ_le_of_lt h)
    simp only [Nat.succ_eq_add_one] at this
    omega

/-! ## The floor of a fraction -/

/-- A fraction at or above 0: the quotient is its floor. -/
theorem floor_above {top whole : Nat} (positive : 0 < whole) :
    top / whole * whole ≤ top ∧ top < (top / whole + 1) * whole := by
  refine ⟨Nat.div_mul_le_self _ _, ?_⟩
  exact (Nat.div_lt_iff_lt_mul positive).mp (Nat.lt_succ_self _)

/-- A fraction below 0 with a rest: the quotient toward 0 is 1 above the floor, and `bounds_floor` takes the 1 off. -/
theorem floor_below {top whole : Nat} (positive : 0 < whole) (rest : top % whole ≠ 0) :
    (-((top / whole : Nat) : Int) - 1) * whole ≤ -(top : Int) ∧
      -(top : Int) < (-((top / whole : Nat) : Int) - 1 + 1) * whole := by
  have whole_top := Nat.div_add_mod top whole
  have small := Nat.mod_lt top positive
  have cast : (whole : Int) * ((top / whole : Nat) : Int) + ((top % whole : Nat) : Int) = top := by
    exact_mod_cast whole_top
  have low : (-((top / whole : Nat) : Int) - 1) * whole = -((whole : Int) * ((top / whole : Nat) : Int)) - whole := by
    rw [Int.sub_mul, Int.neg_mul, Int.one_mul, Int.mul_comm]
  have high : (-((top / whole : Nat) : Int) - 1 + 1) * whole = -((whole : Int) * ((top / whole : Nat) : Int)) := by
    rw [Int.sub_add_cancel, Int.neg_mul, Int.mul_comm]
  rw [low, high]
  omega

/-! ## The bounds of a root -/

/-- A square is at or below a fraction where it is at or below the floor of the fraction. -/
theorem floor_square {top whole r : Nat} (positive : 0 < whole) :
    r * r ≤ top / whole ↔ r * r * whole ≤ top :=
  Nat.le_div_iff_mul_le positive

/-- The lower bound: `lower ^ 2 * whole` is at or below `part * 4 ^ bits`. Thus `lower` is at or below the root of
`part / whole` times `2 ^ bits`. -/
theorem root_lower {part whole bits lower : Nat} (positive : 0 < whole)
    (h : lower * lower ≤ part * 4 ^ bits / whole) : lower * lower * whole ≤ part * 4 ^ bits :=
  (floor_square positive).mp h

/-- The upper bound: `(lower + 1) ^ 2 * whole` is above `part * 4 ^ bits`. -/
theorem root_upper {part whole bits lower : Nat} (positive : 0 < whole)
    (h : part * 4 ^ bits / whole < (lower + 1) * (lower + 1)) :
    part * 4 ^ bits < (lower + 1) * (lower + 1) * whole :=
  (Nat.div_lt_iff_lt_mul positive).mp h

/-- The bounds are equal where the division has no rest and the quotient is the square of the lower bound. That is
where the fraction times `4 ^ bits` is that square, and only there. -/
theorem root_exact {part whole bits lower : Nat} (positive : 0 < whole) :
    (part * 4 ^ bits % whole = 0 ∧ part * 4 ^ bits / whole = lower * lower) ↔
      part * 4 ^ bits = lower * lower * whole := by
  constructor
  · rintro ⟨rest, quotient⟩
    have := Nat.div_add_mod (part * 4 ^ bits) whole
    rw [rest, quotient, Nat.add_zero, Nat.mul_comm] at this
    exact this.symm
  · intro h
    rw [h]
    exact ⟨Nat.mul_mod_left _ _, Nat.mul_div_cancel _ positive⟩

/-! ## The order of two bounded values -/

/-- Values that the integers go into with their order. The real numbers times a power of two are such values. -/
structure Values (α : Type) where
  le : α → α → Prop
  trans : ∀ {a b c : α}, le a b → le b c → le a c
  antisymm : ∀ {a b : α}, le a b → le b a → a = b
  of : Int → α
  strict : ∀ {a b : Int}, le (of a) (of b) → a ≤ b

variable {α : Type} (values : Values α)

/-- `EXACT_BOUNDS_BELOW`: where the upper of `x` is below the lower of `y`, `y` is not at or below `x`. -/
theorem below_sound {x y : α} {upper lower : Int} (x_high : values.le x (values.of upper))
    (y_low : values.le (values.of lower) y) (h : upper < lower) : ¬ values.le y x := by
  intro back
  have := values.strict (values.trans y_low (values.trans back x_high))
  omega

/-- `EXACT_BOUNDS_ABOVE`: where the lower of `x` is above the upper of `y`, `x` is not at or below `y`. -/
theorem above_sound {x y : α} {lower upper : Int} (x_low : values.le (values.of lower) x)
    (y_high : values.le y (values.of upper)) (h : upper < lower) : ¬ values.le x y :=
  below_sound values y_high x_low h

/-- `EXACT_BOUNDS_EQUAL`: where each value has equal bounds and the two are not apart, the values are equal. -/
theorem equal_sound {x y : α} {a b : Int} (x_low : values.le (values.of a) x) (x_high : values.le x (values.of a))
    (y_low : values.le (values.of b) y) (y_high : values.le y (values.of b)) (not_below : ¬ a < b)
    (not_above : ¬ b < a) : x = y := by
  have same : a = b := by omega
  subst same
  exact values.antisymm (values.trans x_high y_low) (values.trans y_high x_low)

end ExactTypes.Bounds
